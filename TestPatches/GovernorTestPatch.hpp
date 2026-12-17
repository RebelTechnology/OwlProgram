#include "TestPatch.hpp"
#include "Governor.h"
#include "DelayLine.h"
#include "Mixer.h"
#include "RandomLFO.h"

/*
 * Unit test for Governor.h: the clipper's curve is linear to the threshold,
 * continuous with a continuous slope, monotone and odd, and holds at the
 * ceiling; below the threshold the output is the input, bit for bit, with
 * and without ADAA and limiter; ADAA gives the mean of the excess over each
 * step, crossfaded to plain ADAA while clipping (against a double-precision
 * integral), a Nyquist square dies out, the output stays within
 * BOUND times the ceiling (the ceiling without ADAA), and ADAA lowers the aliasing of a driven 4.99 kHz sine. A
 * four-line Hadamard loop with a gain of 2 behind a Governor per line stays
 * bounded; with the limiter at 0.4 it settles there, under the threshold.
 */
class GovernorTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // the exact mean of g = x - f(x) over [b, a], by Simpson's rule in double
  static double meanExcess(const Governor& g, double a, double b){
    if(a == b)
      return a - g.clip((float)a);
    const int K = 2000;
    double h = (a - b) / K, sum = 0;
    for(int k = 0; k <= K; ++k){
      double x = b + k * h;
      double e = x - g.clip((float)x);
      sum += (k == 0 || k == K ? 1 : k & 1 ? 4 : 2) * e;
    }
    return sum * h / 3 / (a - b);
  }

  // aliased energy over harmonic energy (dB) of f0 = 499 * SR / 4800, at amp
  static double aliasDb(Governor& g, float amp){
    const int N = 4800, CYCLES = 499;
    g.reset();
    for(int n = 0; n < N; ++n)
      g.process(amp * (float)sin(2 * M_PI * CYCLES * n / (double)N));
    static float y[N];
    for(int n = 0; n < N; ++n)
      y[n] = g.process(amp * (float)sin(2 * M_PI * CYCLES * n / (double)N));
    double total = 0, mean = 0;
    for(int n = 0; n < N; ++n)
      mean += y[n];
    mean /= N;
    for(int n = 0; n < N; ++n)
      total += (y[n] - mean) * (y[n] - mean);
    double harmonic = 0;
    for(int m = 1; CYCLES * m < N / 2; ++m){
      double re = 0, im = 0;
      for(int n = 0; n < N; ++n){
        double ph = 2 * M_PI * (double)((long)CYCLES * m * n % N) / N;
        re += y[n] * cos(ph);
        im += y[n] * sin(ph);
      }
      harmonic += 2 * (re * re + im * im) / N;
    }
    return 10 * log10(std::max(total - harmonic, 1e-30) / harmonic);
  }

  // four lines, Hadamard feedback with gain k behind one Governor per line;
  // 0.2 s of noise, then silence; returns the peak over the last second, and
  // the peak over all
  static void loop(float k, float limiterLevel, float seconds, float& lastPeak, float& peak,
                   bool& finite){
    const int N = 4;
    const int delays[N] = {1031, 1327, 1523, 1871};
    DelayLine<NO_INTERPOLATION>* lines[N];
    Governor* gov[N];
    for(int i = 0; i < N; ++i){
      lines[i] = DelayLine<NO_INTERPOLATION>::create(2048);
      gov[i] = Governor::create(SR);
      if(limiterLevel > 0)
        gov[i]->setLimiter(limiterLevel);
    }
    RandomSource rng(7);
    long len = (long)(seconds * SR);
    peak = lastPeak = 0;
    finite = true;
    for(long n = 0; n < len; ++n){
      float in = n < SR / 5 ? 0.5f * rng.nextBipolar() : 0.0f;
      float s[N];
      for(int i = 0; i < N; ++i)
        s[i] = lines[i]->read(DelayTime(delays[i], 0.0f));
      Mixer<N>::hadamard(s);
      for(int i = 0; i < N; ++i){
        float y = gov[i]->process(k * s[i] + in);
        lines[i]->write(y);
        finite = finite && y == y && fabsf(y) < 1e30f;
        peak = max(peak, fabsf(y));
        if(n >= len - SR)
          lastPeak = max(lastPeak, fabsf(y));
      }
    }
    for(int i = 0; i < N; ++i){
      DelayLine<NO_INTERPOLATION>::destroy(lines[i]);
      Governor::destroy(gov[i]);
    }
  }

  GovernorTestPatch(){
    {
      TEST("curve");
      Governor g(SR, 0.5f, 1.0f);
      float err = 0, slopeJump = 0, prev = 0;
      bool monotone = true, odd = true;
      for(int i = 0; i <= 4000; ++i){
        float x = i * 0.001f;
        float y = g.clip(x);
        if(x <= 0.5f)
          err = max(err, fabsf(y - x));
        monotone = monotone && y >= prev;
        odd = odd && g.clip(-x) == -y;
        prev = y;
      }
      CHECK_EQUAL(err, 0.0f);
      CHECK(monotone);
      CHECK(odd);
      CHECK_EQUAL(g.clip(2.0f), 1.0f);
      CHECK_EQUAL(g.clip(-100.0f), -1.0f);
      // slope 1 into the knee, 0 at its end (T + w = 1.5), continuous value
      const float h = 1e-3f;
      slopeJump = fabsf((g.clip(0.5f + h) - g.clip(0.5f)) / h - 1.0f);
      CHECK(slopeJump < 2e-3f);
      CHECK(fabsf((g.clip(1.5f) - g.clip(1.5f - h)) / h) < 2e-3f);
      CHECK_CLOSE(g.clip(1.0f), 1.0f - 0.25f / 2.0f, 1e-6f);
      // C = T: a hard clipper
      Governor hard(SR, 0.7f, 0.7f);
      CHECK_EQUAL(hard.clip(0.7f), 0.7f);
      CHECK_EQUAL(hard.clip(0.71f), 0.7f);
      CHECK_EQUAL(hard.clip(-3.0f), -0.7f);
      Governor low(SR, 0.7f, 0.2f);
      CHECK_EQUAL(low.getCeiling(), 0.7f);
    }
    {
      TEST("transparent below the threshold");
      Governor* g = Governor::create(SR, 0.5f, 1.0f);
      Governor plain(SR, 0.5f, 1.0f);
      plain.setAntialiasing(false);
      Governor limited(SR, 0.5f, 1.0f);
      limited.setLimiter(0.5f);
      RandomSource rng(3);
      bool same = true;
      for(int n = 0; n < 48000; ++n){
        float x = 0.5f * rng.nextBipolar();
        same = same && g->process(x) == x && plain.process(x) == x && limited.process(x) == x;
      }
      CHECK(same);
      CHECK_EQUAL(limited.getGain(), 1.0f);
      // and in blocks
      float buf[32], ref[32];
      for(int i = 0; i < 32; ++i)
        buf[i] = ref[i] = 0.49f * sinf(i * 0.3f);
      g->process(buf, buf, 32);
      bool block = true;
      for(int i = 0; i < 32; ++i)
        block = block && buf[i] == ref[i];
      CHECK(block);
      // after clipping, transparent again once the crossfade is back
      for(int n = 0; n < 100; ++n)
        g->process(n & 1 ? 1.2f : -0.9f);
      for(int n = 0; n < (int)(Governor::FADE_OUT * SR) + 2; ++n)
        g->process(0.3f * rng.nextBipolar());
      bool again = true;
      for(int n = 0; n < 1000; ++n){
        float x = 0.5f * rng.nextBipolar();
        again = again && g->process(x) == x;
      }
      CHECK(again);
      Governor::destroy(g);
    }
    {
      TEST("ADAA against an exact integral");
      // y = x - mean excess - (1 - b) (x - x1) / 2, b ramping down by
      // fadeIn while either sample is above T and up by fadeOut otherwise
      Governor g(SR, 0.5f, 1.0f);
      const double fadeIn = 1.0 / (Governor::FADE_IN * SR), fadeOut = 1.0 / (Governor::FADE_OUT * SR);
      RandomSource rng(11);
      double err = 0, b = 1;
      float x1 = 0;
      for(int t = 0; t < 8000; ++t){
        // steps of every size, within and across the pieces and signs, and
        // stretches below the threshold for the fade to return
        int k = (t / 500) % 2 ? 4 : t % 4;
        float scale = k == 0 ? 3.0f : k == 1 ? 1.6f : k == 2 ? 0.02f : k == 3 ? 1e-6f : 0.45f;
        float x = k == 2 || k == 3 ? x1 + scale * rng.nextBipolar() : scale * rng.nextBipolar();
        float y = g.process(x);
        b = fabsf(x) > 0.5f || fabsf(x1) > 0.5f ? std::max(b - fadeIn, 0.0) : std::min(b + fadeOut, 1.0);
        double expect = (double)x - meanExcess(g, x, x1) - (1 - b) * 0.5 * ((double)x - x1);
        expect = std::max(-2.0, std::min(2.0, expect));
        err = std::max(err, fabs(y - expect));
        x1 = x;
      }
      CHECK(err < 1e-5);
    }
    {
      TEST("bounded by the ceiling");
      Governor a(SR, 0.3f, 0.8f), b(SR, 0.3f, 0.8f), c(SR, 0.8f, 0.8f);
      b.setAntialiasing(false);
      RandomSource rng(5);
      float peak = 0;
      for(int n = 0; n < 48000; ++n){
        float x = (n & 1 ? 100.0f : 2.0f) * rng.nextBipolar();
        peak = max(peak, max(fabsf(a.process(x)), max(fabsf(b.process(x)), fabsf(c.process(x)))));
      }
      CHECK(peak <= Governor::BOUND * 0.8f);
      float plainPeak = 0;
      for(int n = 0; n < 48000; ++n)
        plainPeak = max(plainPeak, fabsf(b.process(100.0f * rng.nextBipolar())));
      CHECK(plainPeak <= 0.8f);
      // a Nyquist square: the excess average leaves it as it is, so the
      // crossfade to plain ADAA, whose mean is 0, removes it over FADE_IN
      Governor d(SR, 0.5f, 1.0f);
      float q = 0, last = 0;
      for(int n = 0; n < 100; ++n){
        last = fabsf(d.process(n & 1 ? 10.0f : -10.0f));
        q = max(q, last);
      }
      CHECK(q <= Governor::BOUND);
      CHECK_EQUAL(last, 0.0f);
    }
    {
      TEST("ADAA lowers aliasing");
      Governor a(SR, 0.5f, 1.0f), b(SR, 0.5f, 1.0f);
      b.setAntialiasing(false);
      double on = aliasDb(a, 2.0f), off = aliasDb(b, 2.0f);
      debugMessage("alias dB adaa/plain", (float)on, (float)off);
      CHECK(on < off - 6);
      // below the threshold there are no harmonics either way
      CHECK(aliasDb(a, 0.45f) < -90);
    }
    {
      TEST("loop gain 2 stays bounded");
      float last, peak;
      bool finite;
      loop(2.0f, 0, 4, last, peak, finite);
      CHECK(finite);
      CHECK(peak <= Governor::BOUND);
      // it runs away to the clipper and holds there
      CHECK(last > 0.5f);
    }
    {
      TEST("limiter holds a runaway loop below the threshold");
      float last, peak;
      bool finite;
      loop(2.0f, 0.4f, 6, last, peak, finite);
      CHECK(finite);
      CHECK(peak <= Governor::BOUND);
      debugMessage("limited loop last-second peak", last);
      CHECK(last > 0.3f);
      // level / envelope * x rounds to within an ulp of the level
      CHECK(last <= 0.4f * (1 + 1e-6f));
    }
    {
      TEST("reset");
      Governor g(SR);
      g.setLimiter(0.2f);
      for(int n = 0; n < 1000; ++n)
        g.process(0.9f);
      CHECK(g.getGain() < 0.5f);
      g.reset();
      CHECK_EQUAL(g.getGain(), 1.0f);
      CHECK_EQUAL(g.process(0.1f), 0.1f);
    }
  }
};
