#include "TestPatch.hpp"
#include "Korg35.h"
#include "RandomLFO.h"

/*
 * Unit test for Korg35.h. The approximants: saturate within 0.024 of tanh,
 * odd, rising and clamped; tanApprox within 3e-5 relative up to 0.45 fs.
 * Small signals in both modes: the steady-state gain of a sine against
 * the bilinear-mapped 1 / (s^2 + (2 - k) s + 1) and s^2 / (...), and the
 * low-pass's DC gain 1; at r = 0 the filter is linear at any level (the
 * saturation is in the feedback only). The loop solve: a loud input at
 * high resonance, at a held cutoff and one swept per sample, matches a
 * reference that solves the loop to convergence. Self-oscillation: none below r = 1; at the cutoff within
 * 1.5 cents from 50 Hz to 6 kHz at r = 1.05, bounded by the drive, and
 * 10 to 20 cents flat at r = 1.2. A cutoff per sample,
 * held, matches the set cutoff; blocks match samples; reset clears; loud
 * noise at the most resonance and cutoff stays finite and bounded.
 */
class Korg35TestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  static double analyticGain(double f, double fc, double k, bool hp){
    double w = tan(M_PI * f / SR) / tan(M_PI * fc / SR);
    // 1 - w^2 + j (2 - k) w
    double re = 1 - w * w, im = (2 - k) * w;
    return (hp ? w * w : 1.0) / sqrt(re * re + im * im);
  }

  // steady-state gain of a sine at f (amplitude amp), over whole cycles
  static double sineGain(Korg35& z, double f, float amp){
    z.reset();
    const int settle = (int)SR;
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

  // oscillation (frequency, peak) of a kicked filter after 2 s
  static void selfOscillate(Korg35& z, float fc, float r, double& freq, float& peak){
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

  /**
   * The filter in double precision with the loop solved to convergence by
   * bisection on v = sat(P v + Q), sat the same clamped Pade curve.
   */
  struct Reference {
    bool hp;
    double G, k, drive, s1 = 0, s2 = 0, s3 = 0;
    Reference(bool hp, double fc, double r, double drive): hp(hp), k(2 * r), drive(drive) {
      double g = tan(M_PI * fc / SR);
      G = g / (1 + g);
    }
    double sat(double v) const {
      double x = std::min(std::max(drive * v, -3.0), 3.0);
      return x * (27 + x * x) / (27 + 9 * x * x) / drive;
    }
    double process(double x){
      double a = 1 - G;
      double in1 = hp ? a * (x - s1) : G * x + a * s1;
      double A = hp ? a : G, B = hp ? -a * s2 : a * s2;
      double C = hp ? G : a, E = hp ? a * s3 : -a * s3;
      double P = k * A * C, Q = k * (C * (A * in1 + B) + E);
      // v - sat(P v + Q) rises from -inf to inf, with its root in +-1 / drive
      double lo = -1.0 / drive - 1, hi = 1.0 / drive + 1;
      for(int i = 0; i < 80; ++i){
        double mid = 0.5 * (lo + hi);
        if(mid - sat(P * mid + Q) < 0)
          lo = mid;
        else
          hi = mid;
      }
      double u = in1 + 0.5 * (lo + hi);
      double y = A * u + B;
      double lp1 = hp ? x - in1 : in1, lp2 = hp ? u - y : y, lp3 = G * y + a * s3;
      s1 = 2 * lp1 - s1;
      s2 = 2 * lp2 - s2;
      s3 = 2 * lp3 - s3;
      return y;
    }
  };

  Korg35TestPatch(){
    {
      TEST("saturate");
      float err = 0, prev = -2;
      bool odd = true, rising = true;
      for(int i = -4000; i <= 4000; ++i){
        float x = i * 1e-3f;
        float y = Korg35::saturate(x);
        err = max(err, fabsf(y - tanhf(x)));
        odd = odd && y == -Korg35::saturate(-x);
        rising = rising && y >= prev - 1e-6f;
        prev = y;
      }
      CHECK(err < 0.024f);
      CHECK(odd);
      CHECK(rising);
      CHECK_EQUAL(Korg35::saturate(3.0f), 1.0f);
      CHECK_EQUAL(Korg35::saturate(100.0f), 1.0f);
    }
    {
      TEST("tanApprox");
      double err = 0;
      for(int i = 1; i <= 1000; ++i){
        double x = M_PI * 0.45 * i / 1000;
        err = std::max(err, fabs(Korg35::tanApprox((float)x) / tan(x) - 1));
      }
      CHECK(err < 3e-5);
    }
    {
      TEST("small-signal response");
      Korg35 z(SR);
      const float fcs[] = {200, 2000, 8000};
      const float rs[] = {0, 0.5f, 0.9f};
      const float fs[] = {50, 0.5f, 1, 1.5f, 3};
      double worst = 0;
      for(int m = 0; m < 2; ++m){
        z.setMode((Korg35::Mode)m);
        for(float fc : fcs)
          for(float r : rs){
            z.setCutoff(fc);
            z.setResonance(r);
            for(float f : fs){
              double hz = f == 50 ? 50 : f * fc;
              if(hz > 0.4 * SR)
                continue;
              double want = analyticGain(hz, fc, 2 * r, m == 1);
              if(want < 1e-3)
                continue;
              double got = sineGain(z, hz, 1e-4f);
              worst = std::max(worst, fabs(20 * log10(got / want)));
            }
          }
      }
      debugMessage("small-signal worst dB", (float)worst);
      CHECK(worst < 0.01);
    }
    {
      TEST("low-pass DC gain");
      Korg35 z(SR);
      for(float r : {0.0f, 0.5f, 0.9f}){
        z.setResonance(r);
        z.reset();
        float y = 0;
        for(int i = 0; i < 48000; ++i)
          y = z.process(1e-3f);
        CHECK_CLOSE(y / 1e-3f, 1.0f, 1e-3f);
      }
    }
    {
      TEST("linear at r = 0, any level");
      for(int m = 0; m < 2; ++m){
        Korg35 z(SR);
        z.setMode((Korg35::Mode)m);
        z.setCutoff(1000);
        z.setDrive(4);
        double got = sineGain(z, 700, 2.0f), want = analyticGain(700, 1000, 0, m == 1);
        CHECK(fabs(20 * log10(got / want)) < 0.01);
      }
    }
    {
      TEST("loop solve against the converged reference");
      for(int m = 0; m < 2; ++m){
        for(float fc : {300.0f, 3000.0f, 15000.0f}){
          Korg35 z(SR);
          z.setMode((Korg35::Mode)m);
          z.setCutoff(fc);
          z.setResonance(1.2f);
          z.setDrive(2);
          z.reset();
          Reference ref(m == 1, z.getCutoff(), 1.2, 2);
          RandomSource rng(11);
          double err = 0, peak = 0;
          for(int i = 0; i < 4800; ++i){
            float x = 0.8f * rng.nextBipolar();
            double y = z.process(x), want = ref.process(x);
            err = std::max(err, fabs(y - want));
            peak = std::max(peak, fabs(want));
          }
          debugMessage("solve error, peak", (float)err, (float)peak);
          CHECK(err < 1e-3 * peak);
        }
        // a cutoff per sample, swept 200 Hz..15 kHz and back each 32 samples,
        // so the Newton start is the previous block's linear solution
        Korg35 z(SR);
        z.setMode((Korg35::Mode)m);
        z.setResonance(1.2f);
        z.setDrive(2);
        z.reset();
        Reference ref(m == 1, 1000, 1.2, 2);
        RandomSource rng(12);
        float in[32], out[32], fc[32];
        double err = 0, peak = 0;
        for(int b = 0; b < 150; ++b){
          for(int i = 0; i < 32; ++i){
            in[i] = 0.8f * rng.nextBipolar();
            fc[i] = 200 * powf(75.0f, 1 - fabsf(i - 16) / 16.0f);
          }
          z.process(in, out, fc, 32);
          for(int i = 0; i < 32; ++i){
            double g = tan(M_PI * fc[i] / SR);
            ref.G = g / (1 + g);
            double want = ref.process(in[i]);
            err = std::max(err, fabs(out[i] - want));
            peak = std::max(peak, fabs(want));
          }
        }
        debugMessage("swept solve error, peak", (float)err, (float)peak);
        CHECK(err < 1e-3 * peak);
      }
    }
    {
      TEST("no self-oscillation below r = 1");
      for(int m = 0; m < 2; ++m){
        Korg35 z(SR);
        z.setMode((Korg35::Mode)m);
        double f;
        float peak;
        selfOscillate(z, 1000, 0.95f, f, peak);
        CHECK(peak < 1e-6f);
      }
    }
    {
      TEST("self-oscillation");
      for(int m = 0; m < 2; ++m){
        Korg35 z(SR);
        z.setMode((Korg35::Mode)m);
        z.setDrive(2);
        double worst = 0;
        float most = 0;
        for(float fc : {50.0f, 440.0f, 2000.0f, 6000.0f}){
          double f;
          float peak;
          selfOscillate(z, fc, 1.05f, f, peak);
          worst = std::max(worst, fabs(cents(f, fc)));
          most = max(most, peak);
          CHECK(peak > 0.01f);
        }
        debugMessage("self-oscillation cents, peak", (float)worst, most);
        CHECK(worst < 1.5);
        CHECK(most <= 0.5f);
        // harder into the saturation, the pitch goes flat
        double f;
        float peak;
        selfOscillate(z, 440, 1.2f, f, peak);
        debugMessage("r = 1.2 cents", (float)cents(f, 440));
        CHECK(cents(f, 440) < -10 && cents(f, 440) > -20);
      }
    }
    {
      TEST("cutoff per sample, held, matches the set cutoff");
      for(int m = 0; m < 2; ++m){
        Korg35 a(SR), b(SR);
        for(Korg35* z : {&a, &b}){
          z->setMode((Korg35::Mode)m);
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
        Korg35 a(SR), b(SR);
        for(Korg35* z : {&a, &b}){
          z->setMode((Korg35::Mode)m);
          z->setCutoff(1500);
          z->setResonance(1.1f);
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
        Korg35 a(SR), b(SR);
        a.setMode((Korg35::Mode)m);
        b.setMode((Korg35::Mode)m);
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
        Korg35 z(SR);
        z.setMode((Korg35::Mode)m);
        z.setCutoff(SR);
        z.setResonance(10);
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
        CHECK(peak < 4.0f);
      }
    }
  }
};
