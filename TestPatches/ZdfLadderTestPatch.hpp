#include "TestPatch.hpp"
#include "ZdfLadder.h"
#include "RandomLFO.h"

/*
 * Unit test for ZdfLadder.h. The approximants: saturate within 0.024 of
 * tanh, odd, rising and clamped; tanApprox within 3e-5 relative up to
 * 0.45 fs. Small signals in both modes: the steady-state gain of a sine
 * against the bilinear-mapped 1 / ((1 + s)^4 + k), the DC gain 1 / (1 + k)
 * and, compensated, (1 + c k) / (1 + k). Self-oscillation: none below
 * r = 1; STANDARD at the cutoff within 0.5 cent and bounded by 1 / drive;
 * HQ within 3 cents with its tracking, and flat by more than 10 without.
 * A cutoff per sample, held, matches the set cutoff; blocks match samples;
 * reset clears; loud noise at the most resonance and cutoff stays finite.
 */
class ZdfLadderTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  static double analyticGain(double f, double fc, double k){
    double w = tan(M_PI * f / SR) / tan(M_PI * fc / SR);
    // (1 + j w)^4 + k
    double re = 1, im = 0;
    for(int i = 0; i < 4; ++i){
      double r = re - im * w;
      im = re * w + im;
      re = r;
    }
    re += k;
    return 1.0 / sqrt(re * re + im * im);
  }

  // steady-state gain of a sine at f (amplitude amp), over whole cycles
  static double sineGain(ZdfLadder& z, double f, float amp){
    z.reset();
    const int settle = (int)SR * 2;
    int cycles = (int)ceil(f * 0.5);
    int n = (int)round(cycles * SR / f);
    double phase = 0, step = 2 * M_PI * f / SR;
    for(int i = 0; i < settle; ++i, phase += step)
      z.process(amp * (float)sin(phase));
    double re = 0, im = 0;
    for(int i = 0; i < n; ++i, phase += step){
      double y = z.process(amp * (float)sin(phase));
      re += y * sin(phase);
      im += y * cos(phase);
    }
    return 2 * sqrt(re * re + im * im) / n / amp;
  }

  // frequency of a steady oscillation from its upward zero crossings
  static double oscFreq(const float* y, int n){
    double first = -1, last = -1;
    int count = 0;
    for(int i = 1; i < n; ++i){
      if(y[i - 1] < 0 && y[i] >= 0){
        double t = i - 1 + y[i - 1] / (y[i - 1] - y[i]);
        if(first < 0)
          first = t;
        last = t;
        ++count;
      }
    }
    return count > 1 ? (count - 1) * SR / (last - first) : 0;
  }

  // oscillation (frequency, peak) of a kicked ladder after 2 s
  static void selfOscillate(ZdfLadder& z, float fc, float r, double& freq, float& peak){
    z.setCutoff(fc);
    z.setResonance(r);
    z.reset();
    static float y[48000];
    for(int i = 0; i < 2 * (int)SR; ++i)
      z.process(i < 480 ? 0.5f : 0.0f);
    peak = 0;
    for(int i = 0; i < (int)SR; ++i){
      y[i] = z.process(0);
      peak = max(peak, fabsf(y[i]));
    }
    freq = oscFreq(y, (int)SR);
  }

  static double cents(double f, double ref){
    return 1200 * log2(f / ref);
  }

  ZdfLadderTestPatch(){
    {
      TEST("saturate");
      float err = 0, prev = -2;
      bool odd = true, rising = true;
      for(int i = -4000; i <= 4000; ++i){
        float x = i * 1e-3f;
        float y = ZdfLadder::saturate(x);
        err = max(err, fabsf(y - tanhf(x)));
        odd = odd && y == -ZdfLadder::saturate(-x);
        // rising, to float rounding at the flat top
        rising = rising && y >= prev - 1e-6f;
        prev = y;
      }
      CHECK(err < 0.024f);
      CHECK(odd);
      CHECK(rising);
      CHECK_EQUAL(ZdfLadder::saturate(3.0f), 1.0f);
      CHECK_EQUAL(ZdfLadder::saturate(100.0f), 1.0f);
    }
    {
      TEST("tanApprox");
      double err = 0;
      for(int i = 1; i <= 1000; ++i){
        double x = M_PI * 0.45 * i / 1000;
        err = std::max(err, fabs(ZdfLadder::tanApprox((float)x) / tan(x) - 1));
      }
      CHECK(err < 3e-5);
    }
    {
      TEST("small-signal response");
      ZdfLadder z(SR);
      const float fcs[] = {200, 2000, 8000};
      const float rs[] = {0, 0.5f, 0.9f};
      const float fs[] = {50, 0.5f, 1, 1.5f, 3};
      double worst = 0;
      for(int m = 0; m < 2; ++m){
        z.setMode((ZdfLadder::Mode)m);
        for(float fc : fcs)
          for(float r : rs){
            z.setCutoff(fc);
            z.setResonance(r);
            for(float f : fs){
              double hz = f == 50 ? 50 : f * fc;
              if(hz > 0.4 * SR)
                continue;
              double got = sineGain(z, hz, 1e-4f), want = analyticGain(hz, fc, 4 * r);
              worst = std::max(worst, fabs(20 * log10(got / want)));
            }
          }
      }
      debugMessage("small-signal worst dB", (float)worst);
      CHECK(worst < 0.01);
    }
    {
      TEST("DC gain and compensation");
      for(int m = 0; m < 2; ++m){
        ZdfLadder z(SR);
        z.setMode((ZdfLadder::Mode)m);
        z.setCutoff(1000);
        for(float r : {0.0f, 0.5f, 0.9f}){
          for(float c : {0.0f, 0.5f, 1.0f}){
            z.setResonance(r);
            z.setCompensation(c);
            z.reset();
            float y = 0;
            for(int i = 0; i < 48000; ++i)
              y = z.process(1e-3f);
            float k = 4 * r;
            CHECK_CLOSE(y / 1e-3f, (1 + c * k) / (1 + k), 1e-3f);
          }
        }
      }
    }
    {
      TEST("no self-oscillation below r = 1");
      for(int m = 0; m < 2; ++m){
        ZdfLadder z(SR);
        z.setMode((ZdfLadder::Mode)m);
        double f;
        float peak;
        selfOscillate(z, 1000, 0.95f, f, peak);
        CHECK(peak < 1e-6f);
      }
    }
    {
      TEST("STANDARD self-oscillation");
      ZdfLadder z(SR);
      z.setDrive(2);
      double worst = 0;
      float most = 0;
      for(float fc : {50.0f, 440.0f, 2000.0f, 6000.0f}){
        double f;
        float peak;
        selfOscillate(z, fc, 1.2f, f, peak);
        worst = std::max(worst, fabs(cents(f, fc)));
        most = max(most, peak);
        CHECK(peak > 0.01f);
      }
      debugMessage("STANDARD cents, peak", (float)worst, most);
      CHECK(worst < 0.5);
      CHECK(most <= 0.5f);
    }
    {
      TEST("HQ self-oscillation and tracking");
      ZdfLadder z(SR);
      z.setMode(ZdfLadder::HQ);
      double f, bare;
      float peak;
      selfOscillate(z, 1000, 1.1f, f, peak);
      CHECK(peak > 0.01f);
      CHECK(fabs(cents(f, 1000)) < 3);
      z.setTracking(false);
      selfOscillate(z, 1000, 1.1f, bare, peak);
      debugMessage("HQ cents, tracked and bare", (float)cents(f, 1000), (float)cents(bare, 1000));
      CHECK(cents(bare, 1000) < -10);
    }
    {
      TEST("cutoff per sample, held, matches the set cutoff");
      for(int m = 0; m < 2; ++m){
        ZdfLadder a(SR), b(SR);
        for(ZdfLadder* z : {&a, &b}){
          z->setMode((ZdfLadder::Mode)m);
          z->setCutoff(3000);
          z->setResonance(0.8f);
          z->setDrive(2);
          z->reset();
        }
        float in[32], out[32], ref[32], fc[32];
        for(int i = 0; i < 32; ++i)
          fc[i] = 3000;
        RandomSource rng(3);
        float err = 0;
        for(int k = 0; k < 500; ++k){
          for(int i = 0; i < 32; ++i)
            in[i] = 0.5f * rng.nextBipolar();
          a.process(in, ref, 32);
          b.process(in, out, fc, 32);
          for(int i = 0; i < 32; ++i)
            err = max(err, fabsf(out[i] - ref[i]));
        }
        CHECK(err < 1e-3f);
      }
    }
    {
      TEST("blocks match samples");
      for(int m = 0; m < 2; ++m){
        ZdfLadder a(SR), b(SR);
        for(ZdfLadder* z : {&a, &b}){
          z->setMode((ZdfLadder::Mode)m);
          z->setCutoff(1500);
          z->setResonance(1.1f);
          z->setCompensation(0.5f);
          z->setDrive(3);
          z->reset();
        }
        float in[32], out[32];
        bool same = true;
        RandomSource rng(8);
        for(int k = 0; k < 300; ++k){
          for(int i = 0; i < 32; ++i)
            in[i] = rng.nextBipolar();
          a.process(in, out, 32);
          for(int i = 0; i < 32; ++i)
            same = same && out[i] == b.process(in[i]);
        }
        CHECK(same);
      }
    }
    {
      TEST("reset");
      for(int m = 0; m < 2; ++m){
        ZdfLadder a(SR), b(SR);
        a.setMode((ZdfLadder::Mode)m);
        b.setMode((ZdfLadder::Mode)m);
        for(int i = 0; i < 1000; ++i)
          a.process(0.7f);
        a.reset();
        bool same = true;
        for(int i = 0; i < 1000; ++i){
          float x = sinf(i * 0.1f);
          same = same && a.process(x) == b.process(x);
        }
        CHECK(same);
      }
    }
    {
      TEST("loud noise at the limits");
      for(int m = 0; m < 2; ++m){
        ZdfLadder z(SR);
        z.setMode((ZdfLadder::Mode)m);
        z.setCutoff(SR);
        z.setResonance(10);
        z.setCompensation(1);
        z.setDrive(4);
        z.reset();
        CHECK_CLOSE(z.getCutoff(), 0.45f * SR, 1e-2f);
        CHECK_EQUAL(z.getResonance(), 1.5f);
        RandomSource rng(5);
        bool finite = true;
        float peak = 0;
        for(int i = 0; i < 10 * (int)SR; ++i){
          float y = z.process(i < 24000 ? rng.nextBipolar() : 0.0f);
          finite = finite && std::isfinite(y);
          peak = max(peak, fabsf(y));
        }
        debugMessage("loud noise peak", peak);
        CHECK(finite);
        CHECK(peak < (m == 0 ? 0.5f : 10.0f));
      }
    }
  }
};
