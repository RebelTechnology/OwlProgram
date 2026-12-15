#include "TestPatch.hpp"
#include "BlepOsc.h"

/*
 * Unit test for BlepOsc (BlepOsc.h).
 *
 * Every waveform, quality, sync mode and through-zero FM matches a
 * brute-force reference: the naive waveform evaluated on a grid of M points
 * a sample, in double precision, with the same per-sample phase increments
 * and sync rules, convolved with the quality's kernel and delayed by its
 * latency. Increments are multiples of 2^-10, so the float phase is exact
 * and the comparison only sees the BLEP and BLAMP corrections. Also: the
 * frequency from the period, the pulse's mean against 2 pw - 1, block and
 * per-sample rendering agreeing, a PWM ramp within a block making no step,
 * and bounded, finite output at the frequency limits, in either direction,
 * with full-depth FM and sync.
 */
class BlepOscTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr int M = 1024;

  struct Case {
    BlepOsc::Waveform wave;
    BlepOsc::Quality quality;
    BlepOsc::SyncMode sync;
    float freq;   // Hz
    float master; // Hz
    float fmDepth; // through-zero FM index, a sine at fmFreq
    float fmFreq;
  };

  static double kernel(BlepOsc::Quality q, double t){
    t = fabs(t);
    if(q == BlepOsc::TWO_POINT)
      return t < 1 ? 1 - t : 0;
    if(t < 1)
      return (131 - 144 * t * t + 54 * t * t * t) / 213;
    if(t < 2)
      return (2 - t) * (2 - t) * (85 - 44 * t) / 213;
    return 0;
  }

  struct Ref {
    BlepOsc::Waveform wave;
    BlepOsc::SyncMode sync;
    double pw, window;
    double phase = 0, mphase = 0, dir = 1;
    double value() const {
      switch(wave){
      case BlepOsc::SAW:
        return 2 * phase - 1;
      case BlepOsc::PULSE:
        return phase < pw ? 1 : -1;
      default:
        return phase < 0.5 ? 4 * phase - 1 : 3 - 4 * phase;
      }
    }
    // advance by a fraction of a sample at slave increment dt (before dir)
    // and master increment mdt
    void advance(double dt, double mdt){
      phase += dir * dt;
      if(sync != BlepOsc::SYNC_OFF){
        mphase += mdt;
        if(mphase >= 1){
          mphase -= 1;
          // the overshoot since the master's wrap, in phase
          double since = mdt > 0 ? mphase / mdt : 0;
          double back = since * dir * dt;
          double p = phase - back; // the slave phase at the reset
          p -= floor(p);
          if(sync == BlepOsc::SYNC_REVERSE){
            dir = -dir;
            phase = p + since * dir * dt;
          }else{
            bool forward = dir * dt >= 0;
            if(sync == BlepOsc::SYNC_HARD || (forward ? p >= 1 - window : p <= window))
              phase = (forward ? 0 : 1) + since * dir * dt;
          }
        }
      }
      phase -= floor(phase);
    }
  };

  /** Largest |BlepOsc - reference| over n samples after the first 8 */
  static double compare(const Case& c, size_t n, float* out = nullptr){
    BlepOsc* osc = BlepOsc::create(c.freq, SR);
    osc->setWaveform(c.wave);
    osc->setQuality(c.quality);
    osc->setSyncMode(c.sync);
    osc->setSyncWindow(0.5f);
    osc->setPulseWidth(0.3f);
    osc->setSyncFrequency(c.master);
    const float mul = 1.0f / SR;
    const float nf = c.freq * mul;
    const float mdt = c.master * mul;
    Ref ref;
    ref.wave = c.wave;
    ref.sync = c.sync;
    ref.pw = 0.3f;
    ref.window = 0.5;
    // x[i * M + j]: the naive waveform at time i - 1 + (j + 0.5) / M
    double* x = new double[n * M];
    float* y = new float[n];
    for(size_t i = 0; i < n; ++i){
      float fm = c.fmDepth * sinf(2 * float(M_PI) * c.fmFreq * i / SR);
      float dt = clamp(nf * (1 + fm), -0.5f, 0.5f);
      y[i] = osc->generate(fm);
      for(int j = 0; j < M; ++j){
        ref.advance(0.5 * dt / M, 0.5 * mdt / M);
        x[i * M + j] = ref.value();
        ref.advance(0.5 * dt / M, 0.5 * mdt / M);
      }
    }
    int latency = osc->getLatency();
    int half = c.quality == BlepOsc::FOUR_POINT ? 2 : 1;
    double worst = 0;
    for(size_t i = 8; i < n; ++i){
      double centre = (double)i - latency; // y[i] is the filtered x at this time
      double acc = 0;
      // grid points whose time is within half samples of centre
      long lo = (long)((centre - half + 1) * M) - 1, hi = (long)((centre + half + 1) * M) + 1;
      for(long g = max(lo, 0L); g < min(hi, (long)(n * M)); ++g){
        double t = (double)(g / M) - 1 + ((g % M) + 0.5) / M;
        acc += x[g] * kernel(c.quality, centre - t);
      }
      acc /= M;
      worst = max(worst, fabs(acc - y[i]));
      if(out)
        out[i] = y[i];
    }
    delete[] x;
    delete[] y;
    BlepOsc::destroy(osc);
    return worst;
  }

  static bool finiteAndBounded(const float* y, size_t n, float bound){
    for(size_t i = 0; i < n; ++i)
      if(!(fabsf(y[i]) <= bound))
        return false;
    return true;
  }

  BlepOscTestPatch(){
    // 2^-10 multiples of the sample rate: 37 * 46.875 Hz and 16 * 46.875 Hz
    const float F = 37 * SR / 1024, MF = 16 * SR / 1024;
    const BlepOsc::Waveform waves[] = {BlepOsc::SAW, BlepOsc::PULSE, BlepOsc::TRIANGLE};
    const BlepOsc::Quality qualities[] = {BlepOsc::TWO_POINT, BlepOsc::FOUR_POINT};
    {
      TEST("BlepOsc: free running, each waveform and quality, matches the reference");
      for(auto w : waves)
        for(auto q : qualities){
          CHECK(compare({w, q, BlepOsc::SYNC_OFF, F, 0, 0, 0}, 1200) < 0.002);
          CHECK(compare({w, q, BlepOsc::SYNC_OFF, -F, 0, 0, 0}, 1200) < 0.002);
          CHECK(compare({w, q, BlepOsc::SYNC_OFF, 11 * SR / 1024, 0, 0, 0}, 1200) < 0.002);
        }
    }
    {
      TEST("BlepOsc: hard, soft and reversing sync match the reference");
      const BlepOsc::SyncMode modes[] = {BlepOsc::SYNC_HARD, BlepOsc::SYNC_SOFT, BlepOsc::SYNC_REVERSE};
      for(auto m : modes)
        for(auto w : waves)
          for(auto q : qualities){
            CHECK(compare({w, q, m, F, MF, 0, 0}, 1200) < 0.002);
            CHECK(compare({w, q, m, 75 * SR / 1024, 7 * SR / 1024, 0, 0}, 1200) < 0.002);
          }
    }
    {
      TEST("BlepOsc: through-zero FM matches the reference");
      for(auto w : waves)
        for(auto q : qualities){
          CHECK(compare({w, q, BlepOsc::SYNC_OFF, F, 0, 2.0f, 431}, 1500) < 0.01);
          CHECK(compare({w, q, BlepOsc::SYNC_HARD, F, MF, 1.5f, 431}, 1500) < 0.01);
        }
    }
    {
      TEST("BlepOsc: the naive output is the waveform itself");
      BlepOsc* osc = BlepOsc::create(F, SR);
      osc->setQuality(BlepOsc::NAIVE);
      CHECK_EQUAL(osc->getLatency(), 0);
      float p = 0;
      bool same = true;
      for(int i = 0; i < 1000; ++i){
        p += 37.0f / 1024;
        if(p >= 1)
          p -= 1;
        same = same && fabsf(osc->generate() - (2 * p - 1)) < 1e-6f;
      }
      CHECK(same);
      BlepOsc::destroy(osc);
    }
    {
      TEST("BlepOsc: frequency from the period, within 0.001%");
      const float freqs[] = {27.5f, 440, 4186, 15000, -440};
      for(float f : freqs){
        BlepOsc* osc = BlepOsc::create(f, SR);
        const double dt = fabs(f) / SR;
        double first = -1, last = -1, prev = 0;
        int count = 0;
        for(size_t i = 0; i < 48000 * 4; ++i){
          osc->generate();
          // the phase wraps once a cycle; interpolate the wrap's time
          double p = osc->getPhase() / (2 * M_PI);
          if(i > 0 && (f > 0 ? p < prev : p > prev)){
            double t = i - (f > 0 ? p : 1 - p) / dt;
            if(first < 0)
              first = t;
            last = t;
            count++;
          }
          prev = p;
        }
        CHECK_RELATIVE(fabs(f), (count - 1) * SR / (last - first), 1e-5);
        BlepOsc::destroy(osc);
      }
    }
    {
      TEST("BlepOsc: pulse mean is 2 pw - 1");
      const float widths[] = {0.05f, 0.3f, 0.5f, 0.9f};
      for(float pw : widths){
        BlepOsc* osc = BlepOsc::create(440, SR);
        osc->setWaveform(BlepOsc::PULSE);
        osc->setPulseWidth(pw);
        osc->generate();
        double sum = 0;
        const int n = 48000; // 440 whole cycles
        for(int i = 0; i < n; ++i)
          sum += osc->generate();
        CHECK_CLOSE(sum / n, 2 * pw - 1, 2e-3);
        BlepOsc::destroy(osc);
      }
    }
    {
      TEST("BlepOsc: block and per-sample rendering agree");
      for(auto w : waves){
        BlepOsc* a = BlepOsc::create(1234.5f, SR);
        BlepOsc* b = BlepOsc::create(1234.5f, SR);
        a->setWaveform(w);
        b->setWaveform(w);
        a->setSyncMode(BlepOsc::SYNC_HARD);
        b->setSyncMode(BlepOsc::SYNC_HARD);
        a->setSyncFrequency(456.7f);
        b->setSyncFrequency(456.7f);
        a->generate();
        b->generate();
        FloatArray y = FloatArray::create(64);
        float worst = 0;
        for(int k = 0; k < 100; ++k){
          a->generate(y);
          for(int i = 0; i < 64; ++i)
            worst = max(worst, fabsf(y[i] - b->generate()));
        }
        CHECK(worst < 1e-5f);
        FloatArray::destroy(y);
        BlepOsc::destroy(a);
        BlepOsc::destroy(b);
      }
    }
    {
      TEST("BlepOsc: a pulse width change ramps over the block");
      BlepOsc* osc = BlepOsc::create(100, SR);
      osc->setWaveform(BlepOsc::PULSE);
      FloatArray y = FloatArray::create(480);
      osc->generate(y);
      // the edge at pw moves by 0.1 of a cycle over the next 480 samples
      osc->setPulseWidth(0.6f);
      osc->generate(y);
      // the falling edge, which was at 240 samples into a cycle, is between
      // 240 and 288 (pw 0.5 to 0.6 at 480 samples a cycle, ramped)
      int edge = -1;
      for(int i = 1; i < 480; ++i)
        if(y[i - 1] > 0 && y[i] <= 0)
          edge = i;
      CHECK(edge > 240 && edge < 290);
      FloatArray::destroy(y);
      BlepOsc::destroy(osc);
    }
    {
      TEST("BlepOsc: bounded and finite at the limits");
      const size_t n = 48000;
      float* y = new float[n];
      for(auto w : waves)
        for(auto q : qualities){
          const BlepOsc::SyncMode modes[] = {BlepOsc::SYNC_OFF, BlepOsc::SYNC_HARD, BlepOsc::SYNC_SOFT, BlepOsc::SYNC_REVERSE};
          for(auto m : modes){
            BlepOsc* osc = BlepOsc::create(SR, SR); // held to fs / 2
            osc->setWaveform(w);
            osc->setQuality(q);
            osc->setSyncMode(m);
            osc->setSyncFrequency(SR * 0.49f);
            uint32_t seed = 1;
            for(size_t i = 0; i < n; ++i){
              seed = seed * 1664525u + 1013904223u;
              float r = (float)(seed >> 8) / (1 << 24); // [0, 1)
              if(i % 64 == 0){
                osc->setFrequency((r - 0.5f) * SR * 1.2f);
                osc->setPulseWidth(r * 1.2f - 0.1f);
              }
              y[i] = osc->generate(8 * (r - 0.5f));
            }
            CHECK(finiteAndBounded(y, n, 2.5f));
            BlepOsc::destroy(osc);
          }
        }
      delete[] y;
    }
    {
      TEST("BlepOsc: setPhase and reset");
      BlepOsc* osc = BlepOsc::create(440, SR);
      osc->setPhase(float(M_PI));
      CHECK_CLOSE(osc->getPhase(), float(M_PI), 1e-6f);
      osc->setPhase(-float(M_PI) / 2);
      CHECK_CLOSE(osc->getPhase(), 1.5f * float(M_PI), 1e-5f);
      osc->reset();
      CHECK_EQUAL(osc->getPhase(), 0.0f);
      CHECK_EQUAL(osc->getSyncPhase(), 0.0f);
      BlepOsc::destroy(osc);
    }
  }
};
