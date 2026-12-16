#include "TestPatch.hpp"
#include "Decimator.h"

/*
 * Unit test for Decimator.h: at the full rate HOLD is a one-sample delay;
 * at a rate dividing the sample rate HOLD repeats every Nth sample and BLEP
 * is HOLD through (1 + z^-1) / 2; at 5/16 of it BLEP holds a ramp's exact
 * values at the wrap times with the PolyBLEP residuals on the steps; the
 * aliases of a 10 kHz tone held at 12 kHz against the discrete hold's
 * response, and BANDLIMITED's against the bilinear Butterworth's; the
 * passband level; BLEP lowering the step aliasing at a fractional rate; the
 * quantiser's grid, symmetry, clipping and fractional depths; the SNR of a
 * full-scale sine against 6.02 b + 1.76 dB, dithered 4.77 dB less, and the
 * dither removing a quiet sine's harmonics; DC; the clamps; block against
 * per-sample calls, reset and the seed; bounds.
 */
class DecimatorTestPatch : public TestPatch {
public:
  static constexpr int N = 4800; // 0.1 s at 48 kHz: 10 Hz bins
  static constexpr double FS = 48000.0;

  // power at bin k of y[N] (a sine of amplitude a has a^2 / 2)
  static double bin(const float* y, int k){
    double re = 0, im = 0;
    for(int n = 0; n < N; ++n){
      double ph = 2 * M_PI * (double)((long)k * n % N) / N;
      re += y[n] * cos(ph);
      im += y[n] * sin(ph);
    }
    return 2 * (re * re + im * im) / ((double)N * N);
  }

  // power with the mean removed
  static double power(const float* y){
    double mean = 0, p = 0;
    for(int n = 0; n < N; ++n)
      mean += y[n];
    mean /= N;
    for(int n = 0; n < N; ++n)
      p += (y[n] - mean) * (y[n] - mean);
    return p / N;
  }

  // N samples of d's output for a sine of amplitude a at bin k, after N to
  // settle
  static void render(Decimator& d, float* y, int k, double a){
    d.reset();
    for(int n = 0; n < 2 * N; ++n){
      float v = d.process((float)(a * sin(2 * M_PI * (double)((long)k * n % N) / N)));
      if(n >= N)
        y[n - N] = v;
    }
  }

  // the discrete hold of N samples at f
  static double dirichlet(double f, int hold){
    return fabs(sin(M_PI * f * hold / FS) / (hold * sin(M_PI * f / FS)));
  }

  // the eighth-order bilinear Butterworth at f, corner fc
  static double butterworth(double f, double fc){
    return 1 / sqrt(1 + pow(tan(M_PI * f / FS) / tan(M_PI * fc / FS), 16));
  }

  static double db(double p){
    return 10 * log10(p + 1e-30);
  }

  struct Lcg {
    uint32_t s = 2024;
    float next(){ // [0, 1)
      s = s * 1664525u + 1013904223u;
      return (s >> 8) * (1.0f / 16777216.0f);
    }
  };

  DecimatorTestPatch(){
    Decimator* dp = Decimator::create(48000.0f);
    Decimator& d = *dp;
    static float x[N], y[N], z[N];
    Lcg r;
    for(int n = 0; n < N; ++n)
      x[n] = 2 * r.next() - 1;
    {
      TEST("defaults and full rate");
      CHECK_EQUAL(d.getMode(), Decimator::HOLD);
      CHECK_EQUAL(d.getRate(), 48000.0f);
      CHECK_EQUAL(d.getRatio(), 1.0f);
      CHECK_EQUAL(d.getBits(), Decimator::MAX_BITS);
      CHECK_EQUAL(d.getDither(), false);
      CHECK_EQUAL(d.getSampleRate(), 48000.0f);
      // HOLD at the full rate: the input a sample late, bit for bit
      d.process(x, y, N);
      bool delayed = y[0] == 0.0f;
      for(int n = 1; n < N; ++n)
        delayed = delayed && y[n] == x[n - 1];
      CHECK(delayed);
    }
    {
      TEST("integer ratio: HOLD repeats, BLEP is its two-sample mean");
      d.setRate(12000.0f);
      CHECK_EQUAL(d.getRatio(), 0.25f);
      d.reset();
      d.process(x, y, N);
      bool repeats = y[0] == 0.0f;
      for(int n = 1; n < N; ++n)
        repeats = repeats && y[n] == x[((n - 1) / 4) * 4];
      CHECK(repeats);
      d.setMode(Decimator::BLEP);
      CHECK_EQUAL(d.getMode(), Decimator::BLEP);
      d.reset();
      d.process(x, z, N);
      float worst = fabsf(z[0]);
      for(int n = 1; n < N; ++n)
        worst = max(worst, fabsf(z[n] - 0.5f * (y[n] + y[n - 1])));
      CHECK(worst < 1e-6f);
      d.setMode(Decimator::HOLD);
    }
    {
      TEST("fractional ratio: BLEP samples at the wrap times");
      // 15 kHz is 5/16, exact in binary: wrap m at 3.2 m samples, and
      // a ramp's value there is exact
      d.setRate(15000.0f);
      CHECK_EQUAL(d.getRatio(), 0.3125f);
      d.setMode(Decimator::BLEP);
      d.reset();
      const float a = 1e-3f;
      for(int n = 0; n < N; ++n)
        x[n] = a * n - 1.0f;
      d.process(x, y, N);
      // the expected output: for each sample n, the held value and the
      // residuals of the step that falls in (n - 1, n] and of the one in
      // (n, n + 1], then a sample late
      float worst = 0;
      for(int n = 1; n + 1 < N; ++n){
        int m = (int)floor(n / 3.2 + 1e-9); // the last wrap at or before n
        double tm = 3.2 * m, held = a * tm - 1.0;
        double prev = m > 0 ? a * 3.2 * (m - 1) - 1.0 : 0.0;
        double want = held;
        if(n - tm < 1){ // a step in (n - 1, n], t = n - tm before n
          double t = n - tm, u = 1 - t;
          want -= 0.5 * u * u * (held - prev);
        }
        double tn = 3.2 * (m + 1);
        if(tn <= n + 1){ // a step in (n, n + 1]
          double t = n + 1 - tn;
          want += 0.5 * t * t * (a * tn - 1.0 - held);
        }
        worst = max(worst, (float)fabs(y[n + 1] - want));
      }
      debugMessage("ramp error", worst);
      CHECK(worst < 2e-6f);
      d.setMode(Decimator::HOLD);
    }
    {
      TEST("aliases of a 10 kHz tone held at 12 kHz");
      d.setRate(12000.0f);
      // HOLD: the alias at 2 kHz and the tone by the discrete hold
      d.setMode(Decimator::HOLD);
      render(d, y, 1000, 0.5);
      double alias = sqrt(2 * bin(y, 200)) / 0.5, tone = sqrt(2 * bin(y, 1000)) / 0.5;
      debugMessage("hold 2 kHz, 10 kHz", (float)alias, (float)tone);
      CHECK_CLOSE((float)alias, (float)dirichlet(2000, 4), 1e-4f);
      CHECK_CLOSE((float)tone, (float)dirichlet(10000, 4), 1e-4f);
      CHECK_CLOSE((float)alias, 0.95766f, 1e-4f);
      // BLEP: times |cos(pi f / fs)|
      d.setMode(Decimator::BLEP);
      render(d, y, 1000, 0.5);
      alias = sqrt(2 * bin(y, 200)) / 0.5;
      CHECK_CLOSE((float)alias, (float)(dirichlet(2000, 4) * cos(M_PI * 2000 / FS)), 1e-4f);
      // BANDLIMITED: the tone through the prefilter at 5.4 kHz first
      d.setMode(Decimator::BANDLIMITED);
      CHECK_EQUAL(d.getMode(), Decimator::BANDLIMITED);
      render(d, y, 1000, 0.5);
      alias = sqrt(2 * bin(y, 200)) / 0.5;
      double want = butterworth(10000, 5400) * dirichlet(2000, 4) * cos(M_PI * 2000 / FS);
      debugMessage("bandlimited alias dB, expected", (float)(20 * log10(alias)), (float)(20 * log10(want)));
      CHECK(fabs(20 * log10(alias / want)) < 0.05);
      CHECK(20 * log10(alias) < -50);
      // the passband: 1 kHz
      render(d, y, 100, 0.5);
      double level = sqrt(2 * bin(y, 100)) / 0.5;
      want = butterworth(1000, 5400) * dirichlet(1000, 4) * cos(M_PI * 1000 / FS);
      CHECK_CLOSE((float)level, (float)want, 1e-4f);
      d.setMode(Decimator::HOLD);
    }
    {
      TEST("BLEP lowers the step aliasing at a fractional rate");
      // 1 kHz held at 15 kHz: everything but 1, 14 and 16 kHz is aliasing
      // of the hold's images above 24 kHz (and HOLD's jitter)
      d.setRate(15000.0f);
      double ratio[2];
      for(int m = 0; m < 2; ++m){
        d.setMode(m ? Decimator::BLEP : Decimator::HOLD);
        render(d, y, 100, 0.9);
        double on = bin(y, 100) + bin(y, 1400) + bin(y, 1600);
        ratio[m] = db((power(y) - on) / on);
      }
      debugMessage("step alias dB hold, blep", (float)ratio[0], (float)ratio[1]);
      CHECK(ratio[1] < ratio[0] - 15);
      CHECK(ratio[1] < -38);
      d.setMode(Decimator::HOLD);
    }
    {
      TEST("quantiser");
      d.setBits(3);
      CHECK_EQUAL(d.getStep(), 0.25f);
      bool onGrid = true, odd = true, close = true;
      for(float v = -1.5f; v <= 1.5f; v += 0.001f){
        float q = d.quantise(v);
        onGrid = onGrid && q * 4 == floorf(q * 4);
        odd = odd && d.quantise(-v) == -q;
        if(fabsf(v) <= 1)
          close = close && fabsf(q - v) <= 0.125f;
      }
      CHECK(onGrid);
      CHECK(odd);
      CHECK(close);
      CHECK_EQUAL(d.quantise(1.7f), 1.0f);
      CHECK_EQUAL(d.quantise(-9.0f), -1.0f);
      CHECK_EQUAL(d.quantise(1e30f), 1.0f);
      CHECK_EQUAL(d.quantise(0.12f), 0.0f);
      CHECK_EQUAL(d.quantise(0.13f), 0.25f);
      CHECK_EQUAL(d.quantise(-0.13f), -0.25f);
      d.setBits(1);
      CHECK_EQUAL(d.quantise(0.4f), 0.0f);
      CHECK_EQUAL(d.quantise(0.6f), 1.0f);
      CHECK_EQUAL(d.quantise(-0.6f), -1.0f);
      // 2.5 bits: a step of 2^-1.5, the top level two steps
      d.setBits(2.5f);
      CHECK_CLOSE(d.getStep(), 0.35355339f, 1e-7f);
      CHECK_CLOSE(d.quantise(1.0f), 0.70710678f, 1e-6f);
      CHECK_CLOSE(d.quantise(-1.0f), -0.70710678f, 1e-6f);
      CHECK_CLOSE(d.quantise(0.2f), 0.35355339f, 1e-7f);
      CHECK_EQUAL(d.quantise(0.15f), 0.0f);
      // off: unclipped
      d.setBits(30);
      CHECK_EQUAL(d.getBits(), Decimator::MAX_BITS);
      CHECK_EQUAL(d.quantise(1.7f), 1.7f);
      d.setBits(0);
      CHECK_EQUAL(d.getBits(), 1.0f);
      d.setBits(Decimator::MAX_BITS);
    }
    {
      TEST("SNR of a full-scale sine");
      d.setRate(48000.0f);
      // 997 cycles in N, prime to N: every phase once, so the error is
      // spread like noise
      const float depths[3] = {6, 8, 12};
      for(float b : depths){
        for(int dith = 0; dith < 2; ++dith){
          d.setBits(b);
          d.setDither(dith);
          d.setSeed(7);
          render(d, y, 997, 1.0);
          double s = bin(y, 997);
          double snr = db(s / (power(y) - s));
          double want = 6.02 * b + 1.76 - (dith ? 4.77 : 0);
          debugMessage("bits, dither, snr", b, (float)dith, (float)snr);
          CHECK(fabs(snr - want) < 0.4);
        }
      }
      CHECK_EQUAL(d.getDither(), true);
      d.setDither(false);
    }
    {
      TEST("dither removes the harmonics of a quiet sine");
      // dithered, H2-H9 are the noise of step^2 / 4 in their eight bins
      d.setBits(8);
      const double a = 2.3 / 128; // 2.3 steps
      double floor = db(8 * 2 * (1.0 / (128.0 * 128.0 * 4)) / N / (a * a / 2));
      double h[2];
      for(int dith = 0; dith < 2; ++dith){
        d.setDither(dith);
        render(d, y, 100, a);
        double s = bin(y, 100), harm = 0;
        for(int m = 2; m <= 9; ++m)
          harm += bin(y, 100 * m);
        h[dith] = db(harm / s);
      }
      debugMessage("harmonics dB plain, dithered, noise floor", (float)h[0], (float)h[1], (float)floor);
      CHECK(h[0] > -25);
      CHECK(h[1] < floor + 3);
      d.setDither(false);
      d.setBits(Decimator::MAX_BITS);
    }
    {
      TEST("DC");
      const float levels[] = {-0.8f, -0.1f, 0.0f, 0.33f, 0.9f};
      d.setRate(7300.0f);
      d.setBits(5);
      for(int m = 0; m < Decimator::MODE_COUNT; ++m){
        d.setMode((Decimator::Mode)m);
        for(float c : levels){
          d.reset();
          float v = 0;
          for(int n = 0; n < 4000; ++n)
            v = d.process(c);
          CHECK_CLOSE(v, d.quantise(c), m == Decimator::BANDLIMITED ? 1e-5f : 0.0f);
        }
      }
      d.setBits(Decimator::MAX_BITS);
      d.setMode(Decimator::HOLD);
    }
    {
      TEST("clamps");
      d.setRate(1.0f);
      CHECK_EQUAL(d.getRate(), Decimator::MIN_RATE);
      d.setRate(1e6f);
      CHECK_EQUAL(d.getRate(), 48000.0f);
      d.setRate(20000.0f);
      d.setSampleRate(16000.0f);
      CHECK_EQUAL(d.getSampleRate(), 16000.0f);
      CHECK_EQUAL(d.getRate(), 16000.0f);
      d.setSampleRate(48000.0f);
      CHECK_EQUAL(d.getRate(), 16000.0f);
      CHECK_CLOSE(d.getRatio(), 1.0f / 3.0f, 1e-7f);
    }
    {
      TEST("block call, reset and seed");
      for(int n = 0; n < N; ++n)
        x[n] = 2 * r.next() - 1;
      d.setRate(9100.0f);
      d.setBits(6.5f);
      d.setDither(true);
      for(int m = 0; m < Decimator::MODE_COUNT; ++m){
        d.setMode((Decimator::Mode)m);
        d.setSeed(99);
        d.reset();
        d.process(x, y, 100);
        d.process(FloatArray(x + 100, 157), FloatArray(y + 100, 157));
        d.setSeed(99);
        d.reset();
        bool same = true;
        for(int n = 0; n < 257; ++n)
          same = same && d.process(x[n]) == y[n];
        CHECK(same);
      }
      d.setDither(false);
      d.setBits(Decimator::MAX_BITS);
      d.setMode(Decimator::HOLD);
    }
    {
      TEST("bounded");
      d.setDither(true);
      for(int m = 0; m < Decimator::MODE_COUNT; ++m){
        d.setMode((Decimator::Mode)m);
        d.reset();
        float peak = 0;
        bool finite = true;
        for(int n = 0; n < 48000; ++n){
          if(n % 32 == 0){
            d.setRate(40 + 48000 * r.next());
            d.setBits(1 + 23 * r.next());
          }
          float v = d.process(2 * r.next() - 1);
          peak = max(peak, fabsf(v));
          finite = finite && isfinite(v);
        }
        debugMessage("peak, mode", peak, (float)m);
        CHECK(finite);
        // the BLEP residuals overshoot a step by at most half of it, and
        // BANDLIMITED's filter rings
        CHECK(peak < 2.5f);
      }
    }
    Decimator::destroy(dp);
  }
};
