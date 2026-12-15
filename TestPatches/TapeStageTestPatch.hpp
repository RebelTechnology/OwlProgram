#include "TestPatch.hpp"
#include "TapeStage.h"

/*
 * Unit test for TapeStage.h. TapeSaturator: the curve has unity gain at low
 * level, is odd without bias and saturates where it should; ADAA's mean of
 * tanh matches a double-precision integral, and the stage, which keeps the
 * previous sample's antiderivative, gives what taking both each sample
 * gives, across bias changes and reset; bias adds even harmonics; ADAA
 * lowers the aliasing of a driven 4.99 kHz sine; the hysteresis model stays
 * finite and bounded, has about unity gain at low level and a loop (the
 * output differs going up and coming down). TapeEQ: the head bump's gain at
 * its frequency and the loss's -3 dB frequency are as set; the gap and
 * spacing helpers. TapeTransport: the speed deviation's RMS is the set
 * depth; the position stays within the excursion; head delays are
 * tau - (E(t) - E(t - tau)) against a full record of E; seeds repeat.
 * TapeStage: without wow or flutter it is the saturator and the EQ delayed
 * by the latency; blocks match samples.
 */
class TapeStageTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // the exact mean of tanh over [b, a], by Simpson's rule in double
  static double meanTanh(double a, double b){
    if(a == b)
      return tanh(a);
    const int K = 2000;
    double h = (a - b) / K, sum = 0;
    for(int k = 0; k <= K; ++k)
      sum += (k == 0 || k == K ? 1 : k & 1 ? 4 : 2) * tanh(b + k * h);
    return sum * h / 3 / (a - b);
  }

  // level of harmonic m of a sine of CYCLES periods in N samples, dB re the fundamental
  static void harmonics(const float* y, int N, int cycles, int count, double* db){
    double fund = 0;
    for(int m = 1; m <= count; ++m){
      double re = 0, im = 0;
      for(int n = 0; n < N; ++n){
        double ph = 2 * M_PI * (double)((long)cycles * m * n % N) / N;
        re += y[n] * cos(ph);
        im += y[n] * sin(ph);
      }
      double p = re * re + im * im;
      if(m == 1)
        fund = p;
      db[m - 1] = 10 * log10(std::max(p, 1e-30) / fund);
    }
  }

  // aliased over harmonic energy (dB) of f0 = 499 * SR / 4800 at amp
  static double aliasDb(TapeSaturator& s, float amp){
    const int N = 4800, CYCLES = 499;
    s.reset();
    for(int n = 0; n < N; ++n)
      s.process(amp * (float)sin(2 * M_PI * CYCLES * n / (double)N));
    static float y[N];
    for(int n = 0; n < N; ++n)
      y[n] = s.process(amp * (float)sin(2 * M_PI * CYCLES * n / (double)N));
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

  // the gain of a 100 Hz sine's fundamental through s, dB
  static double fundamentalDb(TapeSaturator& s, float amp){
    s.reset();
    double re = 0, im = 0;
    for(int n = 0; n < 9600; ++n){
      float y = s.process(amp * sinf(2 * float(M_PI) * 100 * n / SR));
      if(n >= 4800){
        re += y * cos(2 * M_PI * 100 * n / SR);
        im += y * sin(2 * M_PI * 100 * n / SR);
      }
    }
    return 20 * log10(2 * sqrt(re * re + im * im) / 4800 / amp);
  }

  // |H| in dB of the EQ at freq, from a steady sine
  static double responseDb(TapeEQ& eq, float freq){
    eq.reset();
    const int N = 48000;
    double peak = 0;
    for(int n = 0; n < N; ++n){
      float y = eq.process(sinf(2 * float(M_PI) * freq * (n % 48000) / SR));
      if(n >= N / 2)
        peak = std::max(peak, (double)fabsf(y));
    }
    return 20 * log10(peak);
  }

  TapeStageTestPatch(){
    {
      TEST("curve");
      float drives[] = {0.5f, 1, 4, 20};
      float biases[] = {0, 0.3f, -0.8f};
      for(float g : drives){
        for(float b : biases){
          TapeSaturator s(SR, g, b);
          s.setMode(TapeSaturator::TANH);
          CHECK_EQUAL(s.curve(0), 0.0f);
          // slope 1 at the origin
          float h = 1e-3f / g;
          CHECK_CLOSE((s.curve(h) - s.curve(-h)) / (2 * h), 1.0f, 2e-3f);
          float tb = tanhf(b);
          CHECK_CLOSE(s.curve(1e4f), (1 - tb) / (g * (1 - tb * tb)), 1e-4f);
          CHECK_CLOSE(s.curve(-1e4f), -(1 + tb) / (g * (1 - tb * tb)), 1e-4f);
          if(b == 0){
            bool odd = true;
            for(int i = 0; i < 100; ++i)
              odd = odd && s.curve(-0.03f * i) == -s.curve(0.03f * i);
            CHECK(odd);
          }
        }
      }
    }
    {
      TEST("ADAA against an exact integral");
      RandomSource rng(3);
      double err = 0;
      float x1 = 0;
      for(int t = 0; t < 6000; ++t){
        int k = t % 4;
        float x = k == 0 ? 6.0f * rng.nextBipolar() : k == 1 ? 0.8f * rng.nextBipolar()
          : k == 2 ? x1 + 0.01f * rng.nextBipolar() : x1 + 1e-6f * rng.nextBipolar();
        double e = fabs(TapeSaturator::averageTanh(x, x1) - meanTanh(x, x1));
        err = std::max(err, e);
        x1 = x;
      }
      debugMessage("ADAA max error", (float)err);
      CHECK(err < 2e-4);
      // and the stage applies it with drive, bias and makeup
      TapeSaturator s(SR, 3.0f, 0.2f);
      s.process(0.1f);
      float y = s.process(0.4f);
      double expect = (meanTanh(1.4, 0.5) - tanh(0.2)) / (3 * (1 - tanh(0.2) * tanh(0.2)));
      CHECK_CLOSE(y, (float)expect, 1e-4f);
    }
    {
      TEST("ADAA's kept antiderivative matches taking both each sample");
      TapeSaturator s(SR, 4.0f, 0.3f);
      RandomSource rng(5);
      float g = 4.0f, b = 0.3f, u1 = b, x1 = 0, err = 0;
      for(int t = 0; t < 8000; ++t){
        if(t == 3000){
          b = -0.7f;
          s.setBias(b);
        }
        if(t == 6000){
          s.reset();
          u1 = b;
        }
        int k = t % 3;
        float x = k == 0 ? 2.0f * rng.nextBipolar() : k == 1 ? x1 + 1e-5f * rng.nextBipolar()
          : 0.3f * rng.nextBipolar();
        float u = g * x + b, tb = tanhf(b);
        float expect = (TapeSaturator::averageTanh(u, u1) - tb) / (g * (1 - tb * tb));
        err = max(err, fabsf(s.process(x) - expect));
        u1 = u;
        x1 = x;
      }
      debugMessage("ADAA kept vs both", err);
      CHECK(err <= 1e-7f);
    }
    {
      TEST("bias adds even harmonics");
      const int N = 4800, CYCLES = 10; // 100 Hz
      static float y[N];
      double db0[5], db1[5];
      TapeSaturator s0(SR, 4.0f, 0.0f), s1(SR, 4.0f, 0.4f);
      for(TapeSaturator* s : {&s0, &s1}){
        for(int n = 0; n < N; ++n)
          s->process(0.5f * sinf(2 * float(M_PI) * CYCLES * n / N));
        for(int n = 0; n < N; ++n)
          y[n] = s->process(0.5f * sinf(2 * float(M_PI) * CYCLES * n / N));
        harmonics(y, N, CYCLES, 5, s == &s0 ? db0 : db1);
      }
      debugMessage("H2 H3 unbiased", (float)db0[1], (float)db0[2]);
      debugMessage("H2 H3 biased", (float)db1[1], (float)db1[2]);
      CHECK(db0[1] < -90);
      CHECK(db0[3] < -90);
      CHECK(db0[2] > -20);
      CHECK(db1[1] > -30);
    }
    {
      TEST("ADAA lowers aliasing");
      TapeSaturator a(SR, 4.0f), p(SR, 4.0f);
      p.setMode(TapeSaturator::TANH);
      double on = aliasDb(a, 1.0f), off = aliasDb(p, 1.0f);
      debugMessage("alias dB adaa/plain", (float)on, (float)off);
      CHECK(on < off - 4);
    }
    {
      TEST("hysteresis");
      TapeSaturator s(SR, 1.0f);
      s.setMode(TapeSaturator::HYSTERESIS);
      // the fundamental's gain: 0 dB at its peak, near an input of 1 / drive,
      // about -10 dB at low level
      double g0 = fundamentalDb(s, 1.0f), gLow = fundamentalDb(s, 0.01f);
      debugMessage("hysteresis gain dB at 1 and 0.01", (float)g0, (float)gLow);
      CHECK(fabs(g0) < 0.5);
      CHECK(gLow < -8 && gLow > -12);
      TapeSaturator s4(SR, 4.0f);
      s4.setMode(TapeSaturator::HYSTERESIS);
      CHECK(fabs(fundamentalDb(s4, 0.3f)) < 0.5);
      // a loop: at the same input going up and coming down the output differs
      s.reset();
      float up = 0, down = 0;
      for(int n = 0; n < 9600; ++n){
        float x = sinf(2 * float(M_PI) * 100 * n / SR);
        float y = s.process(x);
        if(n >= 4800 && n % 480 == 0)
          up = y;          // x = 0, rising
        if(n >= 4800 && n % 480 == 240)
          down = y;        // x = 0, falling
      }
      debugMessage("hysteresis at x = 0 rising/falling", up, down);
      CHECK(up < -0.02f);
      CHECK(down > 0.02f);
      // loud noise at high drive: finite and bounded by OUTPUT_GAIN / drive
      TapeSaturator loud(SR, 10.0f);
      loud.setMode(TapeSaturator::HYSTERESIS);
      RandomSource rng(9);
      float big = 0;
      bool finite = true;
      for(int n = 0; n < 96000; ++n){
        float y = loud.process((n & 1 ? 10.0f : 1.0f) * rng.nextBipolar());
        finite = finite && y == y;
        big = max(big, fabsf(y));
      }
      CHECK(finite);
      debugMessage("hysteresis peak at drive 10", big);
      CHECK(big <= TapeSaturator::OUTPUT_GAIN / 10 * (1 + 1e-6f));
    }
    {
      TEST("head bump and loss");
      TapeEQ eq(SR);
      eq.setLowCut(0);
      eq.setHeadBump(100, 3, 1);
      eq.setLoss(10000);
      CHECK_CLOSE((float)responseDb(eq, 100), 3.0f, 0.05f);
      CHECK_CLOSE((float)responseDb(eq, 10000), -3.01f, 0.1f);
      CHECK_CLOSE((float)responseDb(eq, 1000), 0.0f, 0.2f);
      eq.setHeadBump(60, -2, 2);
      eq.setLoss(4000);
      CHECK_CLOSE((float)responseDb(eq, 60), -2.0f, 0.05f);
      CHECK_CLOSE((float)responseDb(eq, 4000), -3.01f, 0.05f);
      eq.setHeadBump(100, 0);
      eq.setLoss(30000);
      CHECK_CLOSE(eq.getLoss(), 0.45f * SR, 1e-3f);
      // the low cut: -3 dB at its frequency, and no DC through
      eq.setLowCut(40);
      CHECK_CLOSE((float)responseDb(eq, 40), -3.01f, 0.05f);
      eq.reset();
      float dc = 0;
      for(int n = 0; n < 48000; ++n)
        dc = eq.process(1.0f);
      CHECK(fabsf(dc) < 1e-3f);
      // the helpers: sinc and exp at -3 dB
      float v = 0.1905f, gap = 4e-6f, d = 1e-6f;
      float fg = TapeEQ::gapLoss(v, gap), x = float(M_PI) * fg * gap / v;
      CHECK_CLOSE(sinf(x) / x, (float)M_SQRT1_2, 1e-3f);
      CHECK_CLOSE(expf(-2 * float(M_PI) * TapeEQ::spacingLoss(v, d) * d / v), (float)M_SQRT1_2, 1e-4f);
      CHECK_EQUAL(TapeEQ(SR).getLowCut(), TapeEQ::DEFAULT_LOW_CUT);
    }
    {
      TEST("transport depth, excursion and seeds");
      TapeTransport* t = TapeTransport::create(SR, 480);
      t->setWow(0.002f);
      t->setFlutter(0.001f);
      double w = 0;
      float pmax = 0;
      const long N = 60 * 48000;
      for(long n = 0; n < N; ++n){
        float e = t->advance();
        w += (double)e * e;
        pmax = max(pmax, fabsf(t->getPosition()));
      }
      float rms = (float)sqrt(w / N);
      debugMessage("speed deviation RMS, position peak", rms, pmax);
      CHECK_RELATIVE(rms, sqrtf(0.002f * 0.002f + 0.001f * 0.001f), 0.1f);
      CHECK(pmax <= 480);
      CHECK(pmax > 10);
      TapeTransport::destroy(t);
      TapeTransport a(SR, 480, 0, NULL, 0, 5), b(SR, 480, 0, NULL, 0, 5), c(SR, 480, 0, NULL, 0, 6);
      a.setWow(0.01f);
      b.setWow(0.01f);
      c.setWow(0.01f);
      bool same = true, differ = false;
      for(int n = 0; n < 4800; ++n){
        float x = a.advance(), y = b.advance(), z = c.advance();
        same = same && x == y;
        differ = differ || x != z;
      }
      CHECK(same);
      CHECK(differ);
    }
    {
      TEST("head delays");
      const size_t MAXD = 20000;
      TapeTransport* t = TapeTransport::create(SR, 2000, MAXD, 1);
      t->setWow(0.005f);
      t->setFlutter(0.002f);
      t->setDelay(4800.5f);
      float r[3] = {1, 2, 3.5f};
      t->setHeads(3, r);
      static float E[60000];
      double err = 0, spread[3] = {0, 0, 0};
      for(int n = 0; n < 60000; ++n){
        t->advance();
        E[n] = t->getPosition();
        if(n >= (int)MAXD){
          for(size_t i = 0; i < 3; ++i){
            double tau = 4800.5 * r[i];
            int k = (int)floor(tau);
            double f = tau - k;
            double ago = E[n - k] + f * (E[n - k - 1] - E[n - k]);
            double expect = tau - (E[n] - ago);
            double d = t->getHeadDelay(i);
            err = std::max(err, fabs(d - expect));
            spread[i] = std::max(spread[i], fabs(d - tau));
          }
        }
      }
      debugMessage("head delay error, head 1 and 3 spread", (float)err, (float)spread[0], (float)spread[2]);
      // linear interpolation of E's history at the control rate
      CHECK(err < 0.05);
      // farther heads move more
      CHECK(spread[2] > spread[0]);
      CHECK(spread[0] > 0.5);
      TapeTransport::destroy(t);
    }
    {
      TEST("stage without wow is saturator and EQ, delayed");
      TapeStage* stage = TapeStage::create(SR);
      TapeSaturator s(SR);
      TapeEQ eq(SR);
      int lat = (int)stage->getLatency();
      CHECK_EQUAL((float)lat, stage->getLatency());
      static float ref[4800];
      RandomSource rng(2);
      float err = 0;
      for(int n = 0; n < 4800; ++n){
        float x = 2 * rng.nextBipolar();
        ref[n] = s.process(x);
        float y = stage->process(x);
        float expect = n >= lat ? ref[n - lat] : 0.0f;
        err = max(err, fabsf(y - eq.process(expect)));
      }
      CHECK(err < 1e-6f);
      TapeStage::destroy(stage);
      TapeStage* direct = TapeStage::create(SR, 0);
      CHECK_EQUAL(direct->getLatency(), 0.0f);
      TapeSaturator s2(SR);
      TapeEQ eq2(SR);
      float e2 = 0;
      for(int n = 0; n < 480; ++n){
        float x = rng.nextBipolar();
        e2 = max(e2, fabsf(direct->process(x) - eq2.process(s2.process(x))));
      }
      CHECK_EQUAL(e2, 0.0f);
      TapeStage::destroy(direct);
    }
    {
      TEST("blocks match samples");
      TapeStage* a = TapeStage::create(SR, 0.01f, 4);
      TapeStage* b = TapeStage::create(SR, 0.01f, 4);
      for(TapeStage* s : {a, b}){
        s->getTransport()->setWow(0.003f);
        s->getTransport()->setFlutter(0.001f);
        s->getSaturator()->setDrive(3);
      }
      float in[32], out[32];
      bool same = true;
      RandomSource rng(8);
      for(int k = 0; k < 300; ++k){
        for(int i = 0; i < 32; ++i)
          in[i] = rng.nextBipolar();
        a->process(in, out, 32);
        for(int i = 0; i < 32; ++i)
          same = same && out[i] == b->process(in[i]);
      }
      CHECK(same);
      TapeStage::destroy(a);
      TapeStage::destroy(b);
    }
  }
};
