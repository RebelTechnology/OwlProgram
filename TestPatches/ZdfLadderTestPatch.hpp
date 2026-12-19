#include "TestPatch.hpp"
#include "ZdfLadder.h"
#include "RandomLFO.h"

/*
 * Unit test for ZdfLadder.h. The approximants: saturate within 0.0014 of
 * tanh, its Taylor series tanh's to x^9, odd, rising and clamped;
 * tanApprox within 3e-5 relative up to 0.45 fs. Small signals in both modes: the steady-state gain of a sine
 * against the bilinear-mapped 1 / ((1 + s)^4 + k), the DC gain 1 / (1 + k)
 * and, compensated, (1 + c k) / (1 + k). Self-oscillation: none below
 * r = 1; STANDARD at the cutoff within 0.5 cent and bounded by 1 / drive;
 * HQ within 3 cents with its tracking, and flat by more than 10 without.
 * A cutoff per sample, held, matches the set cutoff; blocks match samples;
 * reset clears; loud noise at the most resonance and cutoff stays finite.
 * Oversampled, each mode, and HQ with its stages held, passes the same
 * small-signal, DC, block, reset and loud-noise tests (the response
 * against the bilinear map at twice the rate), STANDARD self-oscillates on
 * the cutoff, HQ within 3 cents with either, and a driven sine's alias
 * falls by more than 20 dB (10 with HQ's stages held: at this 10 kHz
 * cutoff its stages pass the sine's harmonics nearly whole).
 */
class ZdfLadderTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  static double analyticGain(double f, double fc, double k, double rate = SR){
    double w = tan(M_PI * f / rate) / tan(M_PI * fc / rate);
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

  // modes 0..4: STANDARD, HQ, both oversampled, then HQ oversampled with
  // its stages held
  static constexpr int MODES = 5;
  static bool isHq(int m){
    return m == 1 || m == 3 || m == 4;
  }
  static void setUp(ZdfLadder& z, int m){
    z.setMode(isHq(m) ? ZdfLadder::HQ : ZdfLadder::STANDARD);
    z.setOversampling(m >= 2);
    z.setStageHold(m == 4);
  }

  // what a sine at f leaves outside its harmonics, in dB of the whole: f
  // completes 151 cycles in 1024 samples (7078 Hz), so the harmonics folded
  // at fs / 2 fall between them
  static double aliasRatio(ZdfLadder& z){
    const double f = SR * 151 / 1024;
    const int n = 8192;
    static float y[n];
    z.reset();
    double step = 2 * M_PI * f / SR;
    for(int i = 0; i < 2 * (int)SR + n; ++i){
      float v = z.process(0.5f * (float)sin(step * i));
      if(i >= 2 * (int)SR)
        y[i - 2 * (int)SR] = v;
    }
    double total = 0, harmonics = 0;
    for(int i = 0; i < n; ++i)
      total += (double)y[i] * y[i];
    for(int h = 1; h * f < SR / 2; ++h){
      double re = 0, im = 0;
      for(int i = 0; i < n; ++i){
        re += y[i] * sin(h * step * (i + 2 * (int)SR));
        im += y[i] * cos(h * step * (i + 2 * (int)SR));
      }
      harmonics += 2 * (re * re + im * im) / n;
    }
    return 10 * log10(max(total - harmonics, 1e-30) / total);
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
      debugMessage("saturate worst", err);
      CHECK(err < 0.0014f);
      CHECK(odd);
      CHECK(rising);
      CHECK_EQUAL(ZdfLadder::saturate(ZdfLadder::SAT_LIMIT), 1.0f);
      CHECK_EQUAL(ZdfLadder::saturate(100.0f), 1.0f);
      CHECK(fabsf(ZdfLadder::saturate(ZdfLadder::SAT_LIMIT * 0.99999f) - 1.0f) < 1e-6f);
    }
    {
      TEST("saturate's Taylor terms");
      // saturate(x) / x = P(x^2) / Q(x^2): its series in x^2 by long
      // division, against tanh(x) / x's to x^8
      const double P[] = {945, 105, 1}, Q[] = {945, 420, 15};
      const double want[] = {1, -1.0 / 3, 2.0 / 15, -17.0 / 315, 62.0 / 2835};
      double c[5], err = 0;
      for(int i = 0; i < 5; ++i){
        c[i] = i < 3 ? P[i] : 0;
        for(int j = 1; j <= 2 && j <= i; ++j)
          c[i] -= Q[j] * c[i - j];
        c[i] /= Q[0];
        err = std::max(err, fabs(c[i] / want[i] - 1));
      }
      CHECK(err < 1e-12);
      // and saturate() is that P / Q
      auto pade = [&](double x){
        double x2 = x * x;
        return x * (P[0] + x2 * (P[1] + x2 * P[2])) / (Q[0] + x2 * (Q[1] + x2 * Q[2]));
      };
      double worst = 0;
      for(int i = 1; i <= 1000; ++i){
        float x = i * ZdfLadder::SAT_LIMIT / 1000;
        worst = std::max(worst, fabs(ZdfLadder::saturate(x) - pade(x)));
      }
      CHECK(worst < 1e-6);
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
      for(int m = 0; m < MODES; ++m){
        setUp(z, m);
        double rate = m >= 2 ? 2 * SR : SR;
        for(float fc : fcs)
          for(float r : rs){
            z.setCutoff(fc);
            z.setResonance(r);
            for(float f : fs){
              double hz = f == 50 ? 50 : f * fc;
              if(hz > 0.4 * SR)
                continue;
              double got = sineGain(z, hz, 1e-4f), want = analyticGain(hz, fc, 4 * r, rate);
              worst = std::max(worst, fabs(20 * log10(got / want)));
            }
          }
      }
      debugMessage("small-signal worst dB", (float)worst);
      CHECK(worst < 0.01);
    }
    {
      TEST("DC gain and compensation");
      for(int m = 0; m < MODES; ++m){
        ZdfLadder z(SR);
        setUp(z, m);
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
      for(int m = 0; m < MODES; ++m){
        ZdfLadder z(SR);
        setUp(z, m);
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
      for(int i = 0; i < 8; ++i){
        float fc = (float[]){50.0f, 440.0f, 2000.0f, 6000.0f}[i & 3];
        z.setOversampling(i >= 4);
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
      z.setTracking(true);
      for(int m = 3; m < MODES; ++m){
        setUp(z, m);
        selfOscillate(z, 1000, 1.1f, f, peak);
        debugMessage("HQ cents oversampled, held", (float)cents(f, 1000), (float)(m == 4));
        CHECK(peak > 0.01f);
        CHECK(fabs(cents(f, 1000)) < 3);
      }
    }
    {
      TEST("cutoff per sample, held, matches the set cutoff");
      for(int m = 0; m < MODES; ++m){
        ZdfLadder a(SR), b(SR);
        for(ZdfLadder* z : {&a, &b}){
          setUp(*z, m);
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
      for(int m = 0; m < MODES; ++m){
        ZdfLadder a(SR), b(SR);
        for(ZdfLadder* z : {&a, &b}){
          setUp(*z, m);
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
      for(int m = 0; m < MODES; ++m){
        ZdfLadder a(SR), b(SR);
        setUp(a, m);
        setUp(b, m);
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
      for(int m = 0; m < MODES; ++m){
        ZdfLadder z(SR);
        setUp(z, m);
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
        CHECK(peak < (isHq(m) ? 10.0f : 0.5f));
      }
    }
    {
      TEST("oversampling lowers the alias");
      for(int m = 0; m < 2; ++m){
        ZdfLadder z(SR);
        z.setMode((ZdfLadder::Mode)m);
        z.setCutoff(10000);
        z.setResonance(0.9f);
        z.setDrive(4);
        double base = aliasRatio(z);
        z.setOversampling(true);
        double over = aliasRatio(z);
        debugMessage("alias dB, 1x and 2x", (float)base, (float)over);
        CHECK(over < base - 20);
        if(m == 1){
          z.setStageHold(true);
          over = aliasRatio(z);
          debugMessage("HQ alias dB, 2x held", (float)over);
          CHECK(over < base - 10);
        }
      }
    }
  }
};
