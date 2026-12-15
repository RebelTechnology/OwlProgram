#include "TestPatch.hpp"
#include "LowPassGate.h"
#include "RandomLFO.h"

/*
 * Unit test for LowPassGate.h. tanApprox within 3e-5 relative up to
 * 0.45 fs. The vactrol against its closed forms: the attack from dark to
 * v = 0.5 and 0.9, and the decay from 1 to 0.1 and 0.01, within 0.5% of the
 * time; without level dependence a plain exponential (1 / e at tau); the
 * attack faster than the release, and both faster when bright. The 2-pole
 * at fixed control: the steady-state gain of a sine against the bilinear-
 * mapped 1 / (s^2 + s / Q + 1) at the light's cutoff, LOWPASS at three Q and
 * BOTH at Q = 0.4 times v; VCA mode is the input times v. Pings: the peak
 * against the closed-form attack over the ping time, the fall from it to
 * -20 dB and -40 dB against the closed-form decay, louder pings lasting
 * longer to the same depth below their own peak. Per-sample control held
 * matches the held control, blocks match samples, reset clears, and loud
 * noise under random control at Q = 10 stays finite and bounded.
 */
class LowPassGateTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  static double lp2Gain(double f, double fc, double Q){
    double w = tan(M_PI * f / SR) / tan(M_PI * fc / SR);
    double re = 1 - w * w, im = w / Q;
    return 1.0 / sqrt(re * re + im * im);
  }

  // steady-state gain of a sine at f, over whole cycles, with the light held at its level
  static double sineGain(LowPassGate& z, double f, float amp){
    float level = z.getLevel();
    z.reset();
    z.setLevel(level);
    const int settle = (int)SR / 2;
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

  // samples (interpolated) for the light to cross target, driving the vactrol at control c
  static double crossing(LowPassGate& z, float c, float target){
    z.setControl(c);
    bool rising = target > z.getLevel();
    float last = z.getLevel();
    for(int i = 0; i < 60 * (int)SR; ++i){
      z.process(0.0f);
      float now = z.getLevel();
      if(rising ? now >= target : now <= target)
        return i + (target - last) / (now - last);
      last = now;
    }
    return -1;
  }

  static double attackTime(double tau, double d, double v){
    return tau * log((1 + d * v) / (1 - v)) / (1 + d);
  }
  static double decayTime(double tau, double d, double v0, double v1){
    return tau * (log(v0 / v1) + log((1 + d * v1) / (1 + d * v0)));
  }

  LowPassGateTestPatch(){
    {
      TEST("tanApprox");
      float err = 0;
      for(float f = 10; f <= 0.45f * SR; f *= 1.05f){
        float x = (float)M_PI * f / SR;
        err = max(err, fabsf(LowPassGate::tanApprox(x) / tanf(x) - 1));
      }
      debugMessage("tan relative error", err);
      CHECK(err < 3e-5);
    }
    {
      TEST("vactrol attack, closed form");
      LowPassGate z(SR);
      z.setMode(LowPassGate::VCA);
      double worst = 0;
      for(float v : {0.5f, 0.9f}){
        z.reset();
        double t = crossing(z, 1, v) / SR;
        double want = attackTime(0.012, 3, v);
        worst = max(worst, fabs(t / want - 1));
      }
      debugMessage("attack time error", (float)worst);
      CHECK(worst < 0.005);
    }
    {
      TEST("vactrol decay, closed form");
      LowPassGate z(SR);
      z.setMode(LowPassGate::VCA);
      double worst = 0;
      for(float v : {0.1f, 0.01f}){
        z.setLevel(1);
        double t = crossing(z, 0, v) / SR;
        double want = decayTime(0.25, 3, 1, v);
        worst = max(worst, fabs(t / want - 1));
      }
      debugMessage("decay time error", (float)worst);
      CHECK(worst < 0.005);
    }
    {
      TEST("no level dependence: exponential");
      LowPassGate z(SR);
      z.setMode(LowPassGate::VCA);
      z.setLevelDependence(0);
      z.setDecay(100);
      z.setAttack(5);
      z.setLevel(1);
      CHECK_CLOSE(crossing(z, 0, expf(-1)) / SR, 0.1, 2e-4);
      z.reset();
      CHECK_CLOSE(crossing(z, 1, 1 - expf(-1)) / SR, 0.005, 2e-5);
    }
    {
      TEST("attack faster than release, both faster when bright");
      LowPassGate z(SR);
      z.reset();
      double up = crossing(z, 1, 0.5f);
      z.setLevel(1);
      double down = crossing(z, 0, 0.5f);
      debugMessage("0 to 0.5, 1 to 0.5 (samples)", (float)up, (float)down);
      CHECK(up > 0 && up * 10 < down);
      // the decay's first 6 dB (1 to 0.5) is quicker than its next (0.5 to 0.25)
      double next = crossing(z, 0, 0.25f);
      CHECK(down < next);
      z.reset();
      double low = crossing(z, 0.2f, 0.1f);
      z.setLevel(0.8f);
      double high = crossing(z, 1, 0.9f);
      CHECK(high < low);
    }
    {
      TEST("2-pole at fixed control");
      LowPassGate z(SR);
      double worst = 0;
      const float freqs[] = {50, 200, 1000, 3000, 8000, 15000};
      for(LowPassGate::Mode m : {LowPassGate::LOWPASS, LowPassGate::BOTH}){
        z.setMode(m);
        for(float Q : {(float)M_SQRT1_2, 2.0f, 5.0f}){
          z.setQ(Q);
          double q = m == LowPassGate::BOTH ? LowPassGate::BOTH_Q : Q;
          for(float c : {0.2f, 0.5f, 0.9f}){
            z.setControl(c);
            z.setLevel(c);
            double fc = z.getCutoff();
            for(float f : freqs){
              double want = lp2Gain(f, fc, q) * (m == LowPassGate::BOTH ? c : 1.0);
              double got = sineGain(z, f, 1e-2f);
              worst = max(worst, fabs(20 * log10(got / want)));
            }
          }
        }
      }
      debugMessage("2-pole worst dB", (float)worst);
      CHECK(worst < 0.01);
    }
    {
      TEST("VCA mode");
      LowPassGate z(SR);
      z.setMode(LowPassGate::VCA);
      z.setControl(0.3f);
      z.setLevel(0.3f);
      bool exact = true;
      for(int i = 0; i < 1000; ++i){
        float x = sinf(i * 0.1f);
        exact = exact && z.process(x) == x * z.getLevel();
      }
      CHECK(exact);
      CHECK_CLOSE(z.getLevel(), 0.3f, 1e-6f);
    }
    {
      TEST("ping peak and decay");
      LowPassGate z(SR);
      z.setMode(LowPassGate::VCA);
      double prevLong = 0;
      for(float level : {0.25f, 0.5f, 1.0f}){
        z.reset();
        z.ping(level);
        float peak = 0;
        int at = 0;
        for(int i = 0; i < (int)SR; ++i){
          z.process(0.0f);
          if(z.getLevel() > peak){
            peak = z.getLevel();
            at = i;
          }
        }
        // the closed-form attack towards c = level over 8 ms: with u = v / level,
        // ln((1 + d level u) / (1 - u)) = (1 + d level) t / tau
        double E = exp((1 + 3 * level) * 0.008 / 0.012);
        double wantPeak = level * (E - 1) / (E + 3 * level);
        CHECK(at == 383);
        CHECK(fabs(peak / wantPeak - 1) < 0.005);
        z.setLevel(peak);
        double t20 = crossing(z, 0, peak * 0.1f) / SR;
        z.setLevel(peak);
        double t40 = crossing(z, 0, peak * 0.01f) / SR;
        double w20 = decayTime(0.25, 3, peak, peak * 0.1), w40 = decayTime(0.25, 3, peak, peak * 0.01);
        debugMessage("ping level, peak, -20 dB s", level, peak, (float)t20);
        CHECK(fabs(t20 / w20 - 1) < 0.005);
        CHECK(fabs(t40 / w40 - 1) < 0.005);
        // a quieter ping is slower to fall its first 20 dB
        CHECK(prevLong == 0 || t20 < prevLong);
        prevLong = t20;
      }
    }
    {
      TEST("per-sample control and blocks");
      LowPassGate a(SR), b(SR), c(SR);
      static float in[960], ya[960], yb[960], yc[960], ctrl[960];
      for(int i = 0; i < 960; ++i){
        in[i] = sinf(i * 0.05f);
        ctrl[i] = 0.7f;
      }
      a.setControl(0.7f);
      a.ping(1);
      b.ping(1);
      c.setControl(0.7f);
      c.ping(1);
      for(int i = 0; i < 960; i += 32){
        a.process(in + i, ya + i, 32);
        b.process(in + i, yb + i, ctrl + i, 32);
      }
      for(int i = 0; i < 960; ++i)
        yc[i] = c.process(in[i]);
      bool same = true;
      for(int i = 0; i < 960; ++i)
        same = same && ya[i] == yb[i] && ya[i] == yc[i];
      CHECK(same);
      CHECK_EQUAL(b.getControl(), 0.7f);
    }
    {
      TEST("reset");
      LowPassGate z(SR);
      z.setControl(1);
      for(int i = 0; i < 4800; ++i)
        z.process(1.0f);
      z.reset();
      CHECK_EQUAL(z.getLevel(), 0.0f);
      z.setControl(0);
      CHECK_EQUAL(z.process(0.0f), 0.0f);
    }
    {
      TEST("loud noise, random control, Q = 10");
      RandomSource rng(7);
      bool finite = true;
      float peak = 0;
      for(LowPassGate::Mode m : {LowPassGate::LOWPASS, LowPassGate::VCA, LowPassGate::BOTH}){
        LowPassGate z(SR);
        z.setMode(m);
        z.setQ(100);
        z.setRange(0, 1e6f);
        CHECK_CLOSE(z.getMaxCutoff(), 0.45f * SR, 1e-2f);
        CHECK_EQUAL(z.getQ(), 10.0f);
        static float x[32], y[32], cv[32];
        for(int b = 0; b < 3 * (int)SR / 32; ++b){
          for(int i = 0; i < 32; ++i){
            x[i] = rng.nextBipolar();
            cv[i] = rng.nextBipolar() * 0.75f + 0.5f;
          }
          z.process(x, y, cv, 32);
          for(int i = 0; i < 32; ++i){
            finite = finite && std::isfinite(y[i]);
            peak = max(peak, fabsf(y[i]));
          }
        }
      }
      debugMessage("loud noise peak", peak);
      CHECK(finite);
      CHECK(peak < 12.0f);
    }
  }
};
