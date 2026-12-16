#include "TestPatch.hpp"
#include "AdditiveBank.h"

/*
 * Unit test for AdditiveBank (AdditiveBank.h), on known answers: the first
 * samples after reset() against a double-precision sum of sines; each
 * partial's frequency and amplitude, measured by demodulation; no partial at
 * or above Nyquist (or the cutoff) after a pitch change, and nothing off the
 * harmonics but rounding; a pitch glide and an amplitude ramp against a
 * double-precision model of the per-call semantics; level within 0.001 dB
 * and frequency within 0.001 cents after ten minutes; analysis envelopes met
 * at their breakpoints, held after the last, at twice the rate, and
 * malformed analyses refused; dropped partials fade, then cost nothing; the
 * same output whatever the block length.
 */
class AdditiveBankTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr size_t BLOCK = 32;

  struct Tone {
    double amp, phase; // amplitude, and phase re sin(2 pi f m / SR)
  };

  // x[0, n) of A sin(2 pi f m / SR + phase), m = at + i: a Blackman-Harris
  // windowed projection
  static Tone demod(const float* x, size_t n, double f, double at){
    double sc = 0, ss = 0, ws = 0;
    for(size_t i = 0; i < n; ++i){
      double u = 2 * M_PI * i / n;
      double w = 0.35875 - 0.48829 * cos(u) + 0.14128 * cos(2 * u) - 0.01168 * cos(3 * u);
      double th = 2 * M_PI * fmod((at + i) * f, SR) / SR;
      sc += w * x[i] * cos(th);
      ss += w * x[i] * sin(th);
      ws += w;
    }
    return {2 * sqrt(sc * sc + ss * ss) / ws, atan2(sc, ss)};
  }

  static double wrap(double p){
    while(p > M_PI)
      p -= 2 * M_PI;
    while(p < -M_PI)
      p += 2 * M_PI;
    return p;
  }

  static void render(AdditiveBank* bank, float* y, size_t n, size_t len = BLOCK){
    for(size_t i = 0; i < n; i += len)
      bank->generate(FloatArray(y + i, min(len, n - i)));
  }

  // The per-call semantics in double precision, for one partial: the
  // frequency steps at a call's start (phase-continuous), the amplitude
  // ramps across it to the target
  struct Model {
    double phase = 0, amp = 0;
    void block(double* y, size_t n, double f, double target, bool snap = false){
      if(snap)
        amp = target;
      double da = (target - amp) / n;
      for(size_t i = 0; i < n; ++i){
        y[i] += (amp + da * i) * sin(phase);
        phase = fmod(phase + 2 * M_PI * f / SR, 2 * M_PI);
      }
      amp = target;
    }
  };

  static double maxError(const float* y, const double* ref, size_t n){
    double e = 0;
    for(size_t i = 0; i < n; ++i)
      e = max(e, fabs(y[i] - ref[i]));
    return e;
  }

  // Power of x[0, n) at DFT bin k (Goertzel), as a sine's A^2 / 2
  static double binPower(const float* x, size_t n, size_t k){
    double c = 2 * cos(2 * M_PI * k / n), s1 = 0, s2 = 0;
    for(size_t i = 0; i < n; ++i){
      double s0 = x[i] + c * s1 - s2;
      s2 = s1;
      s1 = s0;
    }
    double p = s1 * s1 + s2 * s2 - c * s1 * s2;
    return 2 * p / ((double)n * n);
  }

  // Kaiser window, beta 20 (sidelobes below -150 dB, main lobe +-6.5 bins)
  static double kaiser(size_t i, size_t n){
    auto i0 = [](double v){
      double s = 1, t = 1;
      for(int k = 1; k < 60; ++k){
        t *= (v / (2 * k)) * (v / (2 * k));
        s += t;
      }
      return s;
    };
    double r = 2.0 * i / n - 1;
    return i0(20 * sqrt(max(0.0, 1 - r * r))) / i0(20);
  }

  AdditiveBankTestPatch(){
    const float ratios[] = {1, 2.756f, 5.404f, 8.933f, 13.345f, 18.638f, 24.81f, 31.87f};
    const float amps[] = {0.3f, 0.2f, 0.15f, 0.1f, 0.08f, 0.06f, 0.04f, 0.02f};
    const size_t np = sizeof(ratios) / sizeof(ratios[0]);
    const float f0 = 220;
    {
      TEST("AdditiveBank: first samples after reset() are the sum of sines");
      AdditiveBank* bank = AdditiveBank::create(SR, np);
      for(size_t k = 0; k < np; ++k)
        bank->setPartial(k, ratios[k], amps[k]);
      bank->setPartialCount(np);
      bank->setFrequency(f0);
      bank->reset();
      const size_t n = 2048;
      float* y = new float[n];
      render(bank, y, n);
      double err = 0;
      for(size_t m = 0; m < n; ++m){
        double r = 0;
        for(size_t k = 0; k < np; ++k)
          r += amps[k] * sin(2 * M_PI * (double)f0 * ratios[k] * m / SR);
        err = max(err, fabs(y[m] - r));
      }
      CHECK(err < 5e-5);
      debugMessage("first 2048 samples: max error", (float)err);
      CHECK(bank->getActiveCount() == np);
      delete[] y;
      AdditiveBank::destroy(bank);
    }
    {
      TEST("AdditiveBank: partial frequencies within 0.001 cents, amplitudes within 0.001 dB");
      AdditiveBank* bank = AdditiveBank::create(SR, np);
      for(size_t k = 0; k < np; ++k)
        bank->setPartial(k, ratios[k], amps[k]);
      bank->setPartialCount(np);
      bank->setFrequency(f0);
      bank->reset();
      const size_t w = 9600, n = 48000 + w;
      float* y = new float[n];
      render(bank, y, n);
      double worstC = 0, worstD = 0;
      for(size_t k = 0; k < np; ++k){
        double f = (double)f0 * ratios[k];
        Tone a = demod(y, w, f, 0), b = demod(y + 48000, w, f, 48000);
        // the phase change over 1 s against the set frequency's
        double cents = 1200 * log2(1 + wrap(b.phase - a.phase) / (2 * M_PI * f));
        double db = 20 * log10(b.amp / amps[k]);
        worstC = max(worstC, fabs(cents));
        worstD = max(worstD, fabs(db));
      }
      CHECK(worstC < 0.001);
      CHECK(worstD < 0.001);
      debugMessage("worst cents, dB", (float)worstC, (float)worstD);
      delete[] y;
      AdditiveBank::destroy(bank);
    }
    {
      TEST("AdditiveBank: no partial at or above Nyquist after a pitch change");
      const size_t nh = 64;
      AdditiveBank* bank = AdditiveBank::create(SR, nh);
      bank->setHarmonics(nh);
      for(size_t k = 0; k < nh; ++k)
        bank->setAmplitude(k, 0.5f / (k + 1));
      bank->setFrequency(300); // 64 x 300 = 19.2 kHz: all sound
      CHECK_CLOSE(bank->getCutoff(), AdditiveBank::DEFAULT_CUTOFF * SR, 0.0f);
      bank->setCutoff(SR / 2);
      bank->reset();
      float y[BLOCK];
      for(int b = 0; b < 100; ++b)
        bank->generate(FloatArray(y, BLOCK));
      CHECK(bank->getActiveCount() == nh);
      // 700 Hz: harmonics 1..34 below 24 kHz; 35..64 fade out at 300 Hz's
      // frequencies over this call, then stop
      bank->setFrequency(700);
      bool above = false;
      bank->generate(FloatArray(y, BLOCK));
      CHECK(bank->getActiveCount() == nh);
      for(size_t k = 0; k < nh; ++k)
        above |= bank->getPartialFrequency(k) >= SR / 2;
      bank->generate(FloatArray(y, BLOCK));
      CHECK(bank->getActiveCount() == 34);
      for(size_t k = 0; k < nh; ++k)
        above |= bank->getPartialFrequency(k) >= SR / 2;
      CHECK(!above);
      // 700 Hz is bin 70 of 4800 samples. Kaiser-windowed, power off the
      // harmonics' lobes (+-8 bins) is rounding; harmonic 35 at 24.5 kHz
      // would alias to 23.5 kHz, bin 2350, 30 bins from the nearest harmonic
      const size_t n = 4800;
      float* x = new float[n];
      render(bank, x, n);
      for(size_t i = 0; i < n; ++i)
        x[i] *= kaiser(i, n);
      double on = 0, off = 0;
      for(size_t b = 1; b < n / 2; ++b){
        size_t near = (b + 35) / 70 * 70;
        (near > 0 && b + 8 >= near && b <= near + 8 ? on : off) += binPower(x, n, b);
      }
      off = 10 * log10(max(off, 1e-30) / on);
      CHECK(off < -100);
      debugMessage("power off the harmonics at 700 Hz, dB", (float)off);
      // a lower cutoff: harmonics below 10 kHz only
      bank->setCutoff(10000);
      render(bank, x, 2 * BLOCK);
      CHECK(bank->getActiveCount() == 14);
      CHECK_CLOSE(bank->getCutoff(), 10000.0f, 0.0f);
      bank->setCutoff(1e6f);
      CHECK_CLOSE(bank->getCutoff(), SR / 2, 0.0f);
      // the cutoff keeps its fraction of the sample rate
      bank->setSampleRate(2 * SR);
      CHECK_CLOSE(bank->getCutoff(), SR, 0.0f);
      bank->setSampleRate(SR);
      // and back down to 300 Hz: they fade in again
      bank->setFrequency(300);
      render(bank, x, 2 * BLOCK);
      CHECK(bank->getActiveCount() == nh);
      delete[] x;
      AdditiveBank::destroy(bank);
    }
    {
      TEST("AdditiveBank: a pitch glide and an amplitude ramp follow the per-call model");
      AdditiveBank* bank = AdditiveBank::create(SR, 2);
      bank->setPartial(0, 1, 0.5f);
      bank->setPartial(1, 3, 0.25f);
      bank->setPartialCount(2);
      bank->setFrequency(440);
      bank->reset();
      const size_t blocks = 600, n = blocks * BLOCK;
      float* y = new float[n];
      double* ref = new double[n]();
      Model m0, m1;
      for(size_t b = 0; b < blocks; ++b){
        float f = 440 * powf(2.0f, (float)b / blocks); // an octave up
        float a1 = b < 300 ? 0.25f : 0.25f * (1 - (b - 300) / 300.0f);
        bank->setFrequency(f);
        bank->setAmplitude(1, a1);
        bank->generate(FloatArray(y + b * BLOCK, BLOCK));
        m0.block(ref + b * BLOCK, BLOCK, f, 0.5, b == 0);
        m1.block(ref + b * BLOCK, BLOCK, 3.0 * f, a1, b == 0);
      }
      double err = maxError(y, ref, n);
      CHECK(err < 1e-4);
      debugMessage("glide and ramp: max error", (float)err);
      delete[] y;
      delete[] ref;
      AdditiveBank::destroy(bank);
    }
    {
      TEST("AdditiveBank: level within 0.001 dB and frequency within 0.001 cents over 10 minutes");
      const float fs[] = {50, 440, 5000, 18000};
      const size_t nd = 4;
      AdditiveBank* bank = AdditiveBank::create(SR, nd);
      for(size_t k = 0; k < nd; ++k)
        bank->setPartial(k, fs[k] / fs[0], 0.25f);
      bank->setPartialCount(nd);
      bank->setFrequency(fs[0]);
      bank->reset();
      const size_t w = 9600;
      const size_t total = (size_t)(600 * SR);
      const size_t lastA = total - (size_t)SR - w, lastB = total - w;
      float* first = new float[w];
      float* a = new float[w];
      float* b = new float[w];
      float y[BLOCK];
      for(size_t m = 0; m < total; m += BLOCK){
        bank->generate(FloatArray(y, BLOCK));
        for(size_t i = 0; i < BLOCK; ++i){
          size_t t = m + i;
          if(t < w)
            first[t] = y[i];
          else if(t >= lastA && t < lastA + w)
            a[t - lastA] = y[i];
          else if(t >= lastB)
            b[t - lastB] = y[i];
        }
      }
      double worstD = 0, worstC = 0;
      for(size_t k = 0; k < nd; ++k){
        double f = fs[k];
        Tone t0 = demod(first, w, f, 0);
        Tone ta = demod(a, w, f, lastA), tb = demod(b, w, f, lastB);
        double db = 20 * log10(tb.amp / t0.amp);
        double cents = 1200 * log2(1 + wrap(tb.phase - ta.phase) / (2 * M_PI * f));
        worstD = max(worstD, fabs(db));
        worstC = max(worstC, fabs(cents));
        CHECK_CLOSE(t0.amp, 0.25, 1e-5);
      }
      CHECK(worstD < 0.001);
      CHECK(worstC < 0.001);
      debugMessage("10 min: worst level dB, cents", (float)worstD, (float)worstC);
      delete[] first;
      delete[] a;
      delete[] b;
      AdditiveBank::destroy(bank);
    }
    {
      TEST("AdditiveBank: analysis envelopes met at their breakpoints");
      // two partials: 0 at ratio 1 rises to 1 at 0.1 s, falls to 0.5 at
      // 0.3 s and to 0 at 0.5 s; 1 holds 0.25 at ratio 2, glides to ratio 3
      // from 0.2 to 0.4 s, and holds; every breakpoint on a call boundary
      static const float analysis[] = {
        2, 4, 3,
        0, 1, 0,   0.1f, 1, 1,   0.3f, 1, 0.5f,   0.5f, 1, 0,
        0, 2, 0.25f,   0.2f, 2, 0.25f,   0.4f, 3, 0.25f,
      };
      const size_t len = sizeof(analysis) / sizeof(analysis[0]);
      AdditiveBank* bank = AdditiveBank::create(SR, 4);
      CHECK(bank->loadAnalysis(analysis, len));
      CHECK(bank->getPartialCount() == 2);
      CHECK(bank->hasAnalysis());
      bank->setFrequency(500);
      bank->reset();
      const size_t blocks = 900, n = blocks * BLOCK; // 0.6 s
      float* y = new float[n];
      double* ref = new double[n]();
      Model m0, m1;
      for(size_t b = 0; b < blocks; ++b){
        bank->generate(FloatArray(y + b * BLOCK, BLOCK));
        double t = (b + 1) * BLOCK / (double)SR;
        double a0 = t < 0.1 ? t / 0.1 : t < 0.3 ? 1 - 0.5 * (t - 0.1) / 0.2 :
          t < 0.5 ? 0.5 - 0.5 * (t - 0.3) / 0.2 : 0;
        double r1 = t < 0.2 ? 2 : t < 0.4 ? 2 + (t - 0.2) / 0.2 : 3;
        m0.block(ref + b * BLOCK, BLOCK, 500, a0, b == 0);
        m1.block(ref + b * BLOCK, BLOCK, 500 * r1, 0.25, b == 0);
      }
      double err = maxError(y, ref, n);
      CHECK(err < 1e-4);
      debugMessage("envelopes: max error", (float)err);
      CHECK_CLOSE(bank->getEnvelopeTime(), 0.6f, 1e-5f);
      // after the last breakpoint partial 0 is silent and partial 1 holds 0.25
      // at 1500 Hz
      Tone t1 = demod(y + n - 9600, 9600, 1500, n - 9600);
      CHECK_CLOSE(t1.amp, 0.25, 1e-4);
      CHECK(bank->getActiveCount() == 1);
      // twice the rate: 0.1 s of envelope in 0.05 s
      bank->setEnvelopeRate(2);
      bank->reset();
      render(bank, y, (size_t)(0.05 * SR));
      CHECK_CLOSE(bank->getEnvelopeTime(), 0.1f, 1e-5f);
      // malformed analyses are refused and leave the bank as it was
      const float tooMany[] = {5, 1, 1, 1, 1, 1};
      const float shortData[] = {1, 2, 0, 1, 1};
      const float backwards[] = {1, 2, 0.2f, 1, 1, 0.1f, 1, 1};
      const float fractional[] = {1.5f, 1, 0, 1, 1};
      const float longData[] = {1, 1, 0, 1, 1, 7};
      CHECK(!bank->loadAnalysis(tooMany, 6));
      CHECK(!bank->loadAnalysis(shortData, 5));
      CHECK(!bank->loadAnalysis(backwards, 8));
      CHECK(!bank->loadAnalysis(fractional, 5));
      CHECK(!bank->loadAnalysis(longData, 6));
      CHECK(!bank->loadAnalysis(nullptr, 0));
      CHECK(bank->getPartialCount() == 2);
      bank->clearAnalysis();
      CHECK(!bank->hasAnalysis());
      delete[] y;
      delete[] ref;
      AdditiveBank::destroy(bank);
    }
    {
      TEST("AdditiveBank: dropped partials fade over a call, then cost nothing");
      AdditiveBank* bank = AdditiveBank::create(SR, np);
      for(size_t k = 0; k < np; ++k)
        bank->setPartial(k, ratios[k], amps[k]);
      bank->setPartialCount(np);
      bank->setFrequency(f0);
      bank->reset();
      float y[3 * BLOCK];
      render(bank, y, BLOCK);
      float last = y[BLOCK - 1];
      bank->setPartialCount(2);
      render(bank, y, 3 * BLOCK);
      CHECK(bank->getActiveCount() == 2);
      // the fade starts where the last call ended: no step
      CHECK(fabsf(y[0] - last) < 0.2f);
      bank->setPartialCount(0);
      render(bank, y, BLOCK);
      CHECK(bank->getActiveCount() == 2);
      render(bank, y, BLOCK);
      CHECK(bank->getActiveCount() == 0);
      double peakv = 0;
      for(size_t i = 0; i < BLOCK; ++i)
        peakv = max(peakv, (double)fabsf(y[i]));
      CHECK(peakv == 0);
      AdditiveBank::destroy(bank);
    }
    {
      TEST("AdditiveBank: the same output whatever the block length");
      AdditiveBank* a = AdditiveBank::create(SR, np);
      AdditiveBank* b = AdditiveBank::create(SR, np);
      AdditiveBank* c = AdditiveBank::create(SR, np);
      for(size_t k = 0; k < np; ++k){
        a->setPartial(k, ratios[k], amps[k]);
        b->setPartial(k, ratios[k], amps[k]);
        c->setPartial(k, ratios[k], amps[k]);
      }
      a->setPartialCount(np);
      b->setPartialCount(np);
      c->setPartialCount(np);
      a->setFrequency(f0);
      b->setFrequency(f0);
      c->setFrequency(f0);
      a->reset();
      b->reset();
      c->reset();
      const size_t n = 48000;
      float* ya = new float[n];
      float* yb = new float[n];
      float* yc = new float[n];
      render(a, ya, n, 32);
      render(b, yb, n, 7);
      for(size_t i = 0; i < n; ++i)
        yc[i] = c->generate();
      double eb = 0, ec = 0;
      for(size_t i = 0; i < n; ++i){
        eb = max(eb, (double)fabsf(ya[i] - yb[i]));
        ec = max(ec, (double)fabsf(ya[i] - yc[i]));
      }
      CHECK(eb < 1e-5);
      CHECK(ec < 1e-5);
      debugMessage("block 7, one sample against 32: max difference", (float)eb, (float)ec);
      // the phase setters: partial 0 at pi / 2 starts at its amplitude
      a->setPhase(M_PI / 2);
      CHECK_CLOSE(a->getPhase(), (float)M_PI / 2, 1e-5f);
      float s = a->generate();
      CHECK_CLOSE(s, 0.3f + 0.2f * sinf(2.756f * M_PI / 2) + 0.15f * sinf(5.404f * M_PI / 2) +
                  0.1f * sinf(8.933f * M_PI / 2) + 0.08f * sinf(13.345f * M_PI / 2) +
                  0.06f * sinf(18.638f * M_PI / 2) + 0.04f * sinf(24.81f * M_PI / 2) +
                  0.02f * sinf(31.87f * M_PI / 2), 1e-4f);
      delete[] ya;
      delete[] yb;
      delete[] yc;
      AdditiveBank::destroy(a);
      AdditiveBank::destroy(b);
      AdditiveBank::destroy(c);
    }
  }
};
