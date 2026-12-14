#include "TestPatch.hpp"
#include "BBDLine.h"
#include "RandomLFO.h"

/*
 * Unit test for BBDLine.h: unity at DC through every filter order; the
 * delay is N / (2 f_clk) plus the two Butterworth filters' group delay
 * (the impulse response's centroid); a steady sine comes out at
 * |sinc(f / f_clk)| / (1 + (f / f_c)^2K) of its level; the cutoff tracks
 * the clock up to its cap, or stays fixed; a clock step is continuous and
 * scales the pitch by the clock ratio for one transit; a random clock stays
 * bounded; a long run keeps its level (the event recursion is resynced);
 * blocks match samples; the compander is near unity on a steady sine,
 * pushes the bucket noise down in silence, passes an isolated burst's
 * echo at the steady-state gain and lets a burst recirculated at loop gain
 * 0.7 decay below -100 dBFS; the leak is e^(-delay / tau);
 * fewer stages shorten the delay; reset silences the line.
 */
class BBDLineTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // the expected DC group delay, samples: the FIFO's and two Butterworths'
  static double expectedDelay(const BBDLine& b, int order){
    double wc = 2 * M_PI * b.getCutoff();
    return (b.getDelay() + 2 / (wc * sin(M_PI / (2 * order)))) * SR;
  }

  // centroid of the impulse response over len samples, and its sum
  static void impulse(BBDLine& b, int len, double& centroid, double& sum){
    b.reset();
    double m = 0;
    sum = 0;
    for(int n = 0; n < len; ++n){
      double y = b.process(n == 0 ? 1.0f : 0.0f);
      m += n * y;
      sum += y;
    }
    centroid = m / sum;
  }

  // the DFT amplitude at freq (a whole number of periods in len) of the
  // output for a sine of amplitude amp, after settle samples
  static double sineGain(BBDLine& b, float freq, float amp, int settle, int len){
    b.reset();
    double re = 0, im = 0;
    for(int n = 0; n < settle + len; ++n){
      double ph = 2 * M_PI * freq * n / SR;
      float y = b.process(amp * (float)sin(ph));
      if(n >= settle){
        re += y * cos(ph);
        im += y * sin(ph);
      }
    }
    return 2 * sqrt(re * re + im * im) / len / amp;
  }

  // a Hann-windowed sine burst of len samples from n = 0
  static float burst(int n, float freq, float amp, int len){
    if(n >= len)
      return 0;
    double w = 0.5 - 0.5 * cos(2 * M_PI * n / len);
    return amp * (float)(w * sin(2 * M_PI * freq * n / SR));
  }

  static double analytic(const BBDLine& b, double f, int order){
    double x = M_PI * f / b.getClock();
    double sinc = x == 0 ? 1 : sin(x) / x;
    return fabs(sinc) / (1 + pow(f / b.getCutoff(), 2 * order));
  }

  BBDLineTestPatch(){
    {
      TEST("unity at DC, every order");
      for(int order = 1; order <= BBDLine::MAX_ORDER; ++order){
        BBDLine* b = BBDLine::create(SR, 4096, order);
        b->setDelay(0.1f);
        // the mean: the model's own aliasing (the input an impulse train to
        // H_in) leaves a ripple at the clock's beat, and at orders 1 and 2,
        // whose filters pass much of the audio Nyquist, an error in the mean
        double mean = 0;
        for(int n = 0; n < 14400; ++n){
          float y = b->process(1.0f);
          if(n >= 9600)
            mean += y;
        }
        CHECK_CLOSE(mean / 4800, 1.0, order == 1 ? 0.05 : order == 2 ? 0.005 : 1e-3);
        BBDLine::destroy(b);
      }
    }
    {
      TEST("clock, delay and cutoff");
      BBDLine* b = BBDLine::create(SR);
      CHECK_EQUAL(b->getStages(), 4096);
      b->setDelay(0.3f);
      CHECK_CLOSE(b->getClock(), 2048 / 0.3f, 0.01f);
      CHECK_CLOSE(b->getDelay(), 0.3f, 1e-6f);
      CHECK_CLOSE(b->getCutoff(), b->getClock() / 3, 0.01f);
      // capped at fs/4
      b->setDelay(0.02f);
      CHECK_CLOSE(b->getCutoff(), SR / 4, 0.01f);
      // clamped
      b->setClock(10.0f);
      CHECK_EQUAL(b->getClock(), BBDLine::MIN_CLOCK);
      b->setClock(1e7f);
      CHECK_EQUAL(b->getClock(), BBDLine::MAX_CLOCK);
      // fixed cutoff
      b->setTracking(0, 5000);
      b->setDelay(0.3f);
      CHECK_CLOSE(b->getCutoff(), 5000.0f, 0.01f);
      b->setDelay(0.05f);
      CHECK_CLOSE(b->getCutoff(), 5000.0f, 0.01f);
      // a ratio again, a lower cap
      b->setTracking(0.25f, 8000);
      CHECK_CLOSE(b->getCutoff(), 8000.0f, 0.01f);
      b->setDelay(0.3f);
      CHECK_CLOSE(b->getCutoff(), b->getClock() / 4, 0.01f);
      BBDLine::destroy(b);
    }
    {
      TEST("delay, N / (2 f_clk) plus the filters");
      const float delays[] = {0.3f, 0.1f, 0.02f, 0.0123f};
      for(int order : {5, 3}){
        BBDLine* b = BBDLine::create(SR, 4096, order);
        for(float d : delays){
          b->setDelay(d);
          double centroid, sum;
          impulse(*b, (int)(d * SR) + 4000, centroid, sum);
          CHECK_CLOSE(sum, 1.0, order == 5 ? 0.01 : 0.1);
          CHECK_CLOSE(centroid, expectedDelay(*b, order), 0.25);
        }
        BBDLine::destroy(b);
      }
    }
    {
      TEST("steady sine response");
      BBDLine* b = BBDLine::create(SR);
      struct { float delay, freq; } cases[] = {
        {0.3f, 500}, {0.3f, 1500}, {0.3f, 2000}, {0.1f, 1000}, {0.1f, 5000}, {0.02f, 3000}, {0.02f, 10000},
      };
      for(auto c : cases){
        b->setDelay(c.delay);
        double g = sineGain(*b, c.freq, 0.5f, (int)(c.delay * SR) + 2000, 4800);
        double expect = analytic(*b, c.freq, BBDLine::DEFAULT_ORDER);
        CHECK_CLOSE(20 * log10(g), 20 * log10(expect), 0.2);
      }
      BBDLine::destroy(b);
    }
    {
      TEST("clock step: continuous, pitch by the clock ratio");
      BBDLine* b = BBDLine::create(SR);
      b->setDelay(0.1f);
      const float f0 = 500;
      const int step = 12000;
      const int len = step + 4800 + 2400;
      float prev = 0, maxDiffBefore = 0, maxDiffAfter = 0;
      int crossings = 0;
      float last = 0;
      for(int n = 0; n < len; ++n){
        if(n == step)
          b->setDelay(0.05f);
        float y = b->process(0.5f * sinf(2 * (float)M_PI * f0 * n / SR));
        float diff = fabsf(y - prev);
        if(n > 6000 && n < step)
          maxDiffBefore = max(maxDiffBefore, diff);
        if(n >= step && n < step + 2400)
          maxDiffAfter = max(maxDiffAfter, diff);
        // the transit after the step, 50 ms: samples written at the old
        // clock, read twice as fast, an octave up; count over 40 ms of it
        if(n >= step + 240 && n < step + 2160 && last < 0 && y >= 0)
          ++crossings;
        last = y;
        prev = y;
      }
      // no jump: the slope at most the octave's (twice the steady one),
      // with the filters' overshoot at the corner
      CHECK(maxDiffAfter < 2.5f * maxDiffBefore);
      CHECK_CLOSE((float)crossings, 2 * f0 * 0.04f, 1.0f);
      BBDLine::destroy(b);
    }
    {
      TEST("random clock: bounded");
      BBDLine* b = BBDLine::create(SR);
      RandomSource rng(5);
      bool finite = true;
      float peak = 0;
      for(int block = 0; block < 3000; ++block){
        float clock = BBDLine::MIN_CLOCK * powf(BBDLine::MAX_CLOCK / BBDLine::MIN_CLOCK, 0.5f + 0.5f * rng.nextBipolar());
        b->setClock(clock);
        for(int i = 0; i < 32; ++i){
          float y = b->process(0.5f * rng.nextBipolar());
          finite = finite && y == y;
          peak = max(peak, fabsf(y));
        }
      }
      CHECK(finite);
      CHECK(peak < 2.0f);
      BBDLine::destroy(b);
    }
    {
      TEST("long run keeps its level");
      BBDLine* b = BBDLine::create(SR);
      b->setDelay(0.0347f);
      const float f0 = 1000;
      double first = 0, lastLevel = 0;
      const int len = 48000 * 40;
      for(int n = 0; n < len; ++n){
        float ph = 2 * (float)M_PI * f0 * (n % 48) / SR;
        float y = b->process(0.5f * sinf(ph));
        if(n >= 4800 && n < 9600)
          first += y * y;
        if(n >= len - 4800)
          lastLevel += y * y;
      }
      CHECK_CLOSE(10 * log10(lastLevel / first), 0.0, 0.01);
      BBDLine::destroy(b);
    }
    {
      TEST("blocks match samples");
      BBDLine* a = BBDLine::create(SR);
      BBDLine* b = BBDLine::create(SR);
      FloatArray in = FloatArray::create(32);
      FloatArray out = FloatArray::create(32);
      RandomSource rng(9);
      bool same = true;
      for(int block = 0; block < 500; ++block){
        float d = 0.02f + 0.01f * (block % 7);
        a->setDelay(d);
        b->setDelay(d);
        for(int i = 0; i < 32; ++i)
          in[i] = rng.nextBipolar();
        a->process(in, out);
        for(int i = 0; i < 32; ++i)
          same = same && out[i] == b->process(in[i]);
      }
      CHECK(same);
      FloatArray::destroy(in);
      FloatArray::destroy(out);
      BBDLine::destroy(a);
      BBDLine::destroy(b);
    }
    {
      TEST("compander");
      BBDLine* b = BBDLine::create(SR);
      b->setDelay(0.1f);
      double plain = sineGain(*b, 1000, 0.25f, 9600, 9600);
      b->setCompander(true);
      double companded = sineGain(*b, 1000, 0.25f, 9600, 9600);
      CHECK_CLOSE(20 * log10(companded / plain), 0.0, 0.5);
      // bucket noise in silence, with and without
      b->setNoise(0.001f);
      double on = 0, off = 0;
      for(int k = 0; k < 2; ++k){
        b->setCompander(k == 0);
        b->reset();
        double e = 0;
        for(int n = 0; n < 48000; ++n){
          float y = b->process(0.0f);
          if(n >= 24000)
            e += y * y;
        }
        (k == 0 ? on : off) = e / 24000;
      }
      CHECK(off > 0);
      CHECK(10 * log10(on / off) < -30);
      BBDLine::destroy(b);
    }
    {
      TEST("compander: a burst's echo has the steady-state gain");
      BBDLine* b = BBDLine::create(SR);
      b->setDelay(0.1f);
      b->setCompander(true);
      double steady = sineGain(*b, 1000, 0.25f, 9600, 9600);
      for(float amp : {0.25f, 0.025f}){
        b->reset();
        double in = 0, out = 0;
        for(int n = 0; n < 14400; ++n){
          float x = burst(n, 1000, amp, 2400);
          in += x * x;
          float y = b->process(x);
          out += y * y;
        }
        CHECK_CLOSE(10 * log10(out / in), 20 * log10(steady), 0.1);
      }
      BBDLine::destroy(b);
    }
    {
      TEST("compander: a recirculated burst decays");
      BBDLine* b = BBDLine::create(SR);
      b->setDelay(0.3f);
      b->setCompander(true);
      b->setNoise(0.001f);
      float y = 0, peak = 0;
      for(int n = 0; n < 20 * 48000; ++n){
        y = b->process(burst(n, 1000, 0.5f, 2400) + 0.7f * y);
        if(n >= 19 * 48000)
          peak = max(peak, fabsf(y));
      }
      CHECK(peak > 0);
      CHECK(20 * log10(peak) < -100);
      BBDLine::destroy(b);
    }
    {
      TEST("leak");
      BBDLine* b = BBDLine::create(SR);
      b->setDelay(0.3f);
      b->setLeak(1.0f);
      float y = 0;
      for(int n = 0; n < 24000; ++n)
        y = b->process(1.0f);
      CHECK_CLOSE(y, expf(-0.3f), 1e-4f);
      b->setLeak(0);
      for(int n = 0; n < 24000; ++n)
        y = b->process(1.0f);
      CHECK_CLOSE(y, 1.0f, 1e-4f);
      BBDLine::destroy(b);
    }
    {
      TEST("stages");
      BBDLine* b = BBDLine::create(SR, 4096);
      b->setStages(1024);
      CHECK_EQUAL(b->getStages(), 1024);
      b->setClock(20480);
      CHECK_CLOSE(b->getDelay(), 512 / 20480.0f, 1e-6f);
      double centroid, sum;
      impulse(*b, 4000, centroid, sum);
      CHECK_CLOSE(centroid, expectedDelay(*b, BBDLine::DEFAULT_ORDER), 0.25);
      b->setStages(100000);
      CHECK_EQUAL(b->getStages(), 4096);
      BBDLine::destroy(b);
    }
    {
      TEST("reset");
      BBDLine* b = BBDLine::create(SR);
      b->setDelay(0.01f);
      RandomSource rng(1);
      for(int n = 0; n < 4800; ++n)
        b->process(rng.nextBipolar());
      b->reset();
      bool silent = true;
      for(int n = 0; n < 4800; ++n)
        silent = silent && b->process(0.0f) == 0.0f;
      CHECK(silent);
      BBDLine::destroy(b);
    }
  }
};
