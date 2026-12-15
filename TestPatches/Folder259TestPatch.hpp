#include "TestPatch.hpp"
#include "Folder259.h"

/*
 * Unit test for Folder259.h: the static fold curve against the paper's
 * printed cell equations and against its exact continuous form (folds,
 * peaks, slopes); odd symmetry, exact, and no even harmonics; DC giving the
 * static curve, through the tone pole at unity; the ADAA mean against a
 * double-precision integral over random segments of every length and
 * across the thresholds; the tone pole's -3 dB at 1.33 kHz; drive, the
 * per-sample drive call, the block call and reset; bounds; and ADAA
 * lowering the aliasing of a driven 4.99 kHz sine against the naive fold.
 */
class Folder259TestPatch : public TestPatch {
public:
  // the printed equations, as printed: each cell slope Vin - offset sgn(Vin)
  // over its threshold, 0 under it
  static double printed(double v){
    const double t[5] = {0.6, 2.994, 5.46, 1.8, 4.08};
    const double a[5] = {0.8333, 0.3768, 0.2829, 0.5743, 0.2673};
    const double b[5] = {0.5, 1.1281, 1.5446, 1.0338, 1.0907};
    const double c[5] = {-12.000, -27.777, -21.428, 17.647, 36.363};
    double s = v < 0 ? -1 : 1, y = 5.000 * v;
    for(int k = 0; k < 5; ++k)
      if(fabs(v) > t[k])
        y += c[k] * (a[k] * v - b[k] * s);
    return y;
  }

  // the continuous form in double: each cell slope (Vin - threshold sgn(Vin))
  static double model(double v){
    double y = 5.0 * v;
    for(int k = 0; k < 5; ++k){
      double t = Folder259::T[k];
      if(fabs(v) > t)
        y += (double)Folder259::C[k] * Folder259::A[k] * (v - (v < 0 ? -t : t));
    }
    return y;
  }

  // its antiderivative, 0 at 0
  static double integral(double v){
    double y = 2.5 * v * v;
    for(int k = 0; k < 5; ++k){
      double t = Folder259::T[k], u = fabs(v);
      if(u > t)
        y += (double)Folder259::C[k] * Folder259::A[k] * 0.5 * (u - t) * (u - t);
    }
    return y;
  }

  static double exactMean(float a, float b){
    double d = (double)a - b;
    if(fabs(d) < 1e-12)
      return model(a);
    return (integral(a) - integral(b)) / d;
  }

  struct Lcg {
    uint32_t s = 12345;
    float next(){ // [0, 1)
      s = s * 1664525u + 1013904223u;
      return (s >> 8) * (1.0f / 16777216.0f);
    }
  };

  // power of harmonic m of a whole number of CYCLES periods in y[N]
  static double harmonic(const float* y, int N, int cycles, int m){
    double re = 0, im = 0;
    for(int n = 0; n < N; ++n){
      double ph = 2 * M_PI * (double)((long)cycles * m * n % N) / N;
      re += y[n] * cos(ph);
      im += y[n] * sin(ph);
    }
    return 2 * (re * re + im * im) / N;
  }

  // aliased energy over harmonic energy (dB) of f0 = 499 * 48000 / 4800 at
  // unit amplitude
  static double aliasDb(Folder259& g){
    const int N = 4800, CYCLES = 499;
    static float y[N];
    g.reset();
    for(int n = 0; n < N; ++n)
      g.process((float)sin(2 * M_PI * CYCLES * n / (double)N));
    for(int n = 0; n < N; ++n)
      y[n] = g.process((float)sin(2 * M_PI * CYCLES * n / (double)N));
    double total = 0, mean = 0;
    for(int n = 0; n < N; ++n)
      mean += y[n];
    mean /= N;
    for(int n = 0; n < N; ++n)
      total += (y[n] - mean) * (y[n] - mean);
    double h = 0;
    for(int m = 1; CYCLES * m < N / 2; ++m)
      h += harmonic(y, N, CYCLES, m);
    return 10 * log10(std::max(total - h, 1e-30) / h);
  }

  Folder259TestPatch(){
    Folder259* fp = Folder259::create(48000.0f);
    Folder259& f = *fp;
    {
      TEST("static fold against the printed model");
      float worstPrinted = 0, worstModel = 0;
      for(float v = -12; v <= 12; v += 0.0007f){
        worstPrinted = std::max(worstPrinted, fabsf(Folder259::fold(v) - (float)printed(v)));
        worstModel = std::max(worstModel, fabsf(Folder259::fold(v) - (float)model(v)));
      }
      debugMessage("fold error printed/continuous", worstPrinted, worstModel);
      // the printed offsets are the slope times the threshold, rounded
      CHECK(worstPrinted < 7e-3f);
      // float rounding of terms up to about 80
      CHECK(worstModel < 2e-5f);
      // folds and peaks
      const float folds[5] = {0.6f, 1.8f, 2.994f, 4.08f, 5.46f};
      const float peaks[5] = {3.0f, -2.99952f, 3.131756f, -2.658037f, 3.398132f};
      for(int k = 0; k < 5; ++k)
        CHECK_CLOSE(Folder259::fold(folds[k]), peaks[k], 2e-5f);
      CHECK_CLOSE(Folder259::SLOPE, -1.6734528f, 1e-5f);
      CHECK_CLOSE(Folder259::fold(1e-3f) / 1e-3f, 5.0f, 1e-3f);
      CHECK_CLOSE((Folder259::fold(11.0f) - Folder259::fold(10.0f)), Folder259::SLOPE, 1e-4f);
      CHECK_EQUAL(Folder259::fold(0.0f), 0.0f);
      // the slopes between folds alternate: -5, 5.13, -5.33, 4.39
      CHECK_CLOSE((Folder259::fold(1.5f) - Folder259::fold(1.0f)) / 0.5f, -5.0f, 1e-3f);
      CHECK_CLOSE((Folder259::fold(2.5f) - Folder259::fold(2.0f)) / 0.5f, 5.134f, 1e-2f);
      // shape is the fold at the drive, over 5
      f.setDrive(3.0f);
      CHECK_EQUAL(f.getDrive(), 3.0f);
      CHECK_CLOSE(f.shape(0.2f), 0.2f * Folder259::fold(0.6f), 1e-6f);
      f.setDrive(1.0f);
    }
    {
      TEST("symmetry");
      bool odd = true, oddMean = true;
      Lcg r;
      for(int i = 0; i < 100000; ++i){
        float a = 24 * r.next() - 12, b = a + (r.next() - 0.5f) * (i & 1 ? 0.01f : 8.0f);
        odd = odd && Folder259::fold(-a) == -Folder259::fold(a);
        oddMean = oddMean && Folder259::foldMean(-a, -b) == -Folder259::foldMean(a, b);
      }
      CHECK(odd);
      CHECK(oddMean);
      // a sine through it, ADAA on and the tone pole too, has no even
      // harmonics and no DC
      const int N = 4800, CYCLES = 10;
      static float y[N];
      f.setDrive(6.0f);
      f.reset();
      for(int n = 0; n < N; ++n)
        f.process((float)sin(2 * M_PI * CYCLES * n / (double)N));
      double dc = 0;
      for(int n = 0; n < N; ++n){
        y[n] = f.process((float)sin(2 * M_PI * CYCLES * n / (double)N));
        dc += y[n];
      }
      dc /= N;
      double h1 = harmonic(y, N, CYCLES, 1), even = 0, odds = 0;
      for(int m = 2; m <= 20; ++m)
        (m % 2 ? odds : even) += harmonic(y, N, CYCLES, m);
      debugMessage("dc, even/fundamental dB, odd/fundamental dB", (float)dc,
                   (float)(10 * log10(even / h1 + 1e-30)), (float)(10 * log10(odds / h1)));
      CHECK(fabs(dc) < 1e-5);
      CHECK(10 * log10(even / h1 + 1e-30) < -100);
      CHECK(10 * log10(odds / h1) > -20);
      f.setDrive(1.0f);
    }
    {
      TEST("DC gives the static curve");
      const float levels[] = {-1.0f, -0.4f, 0.0f, 0.1f, 0.33f, 0.9f};
      for(int tone = 0; tone < 2; ++tone){
        f.setTone(tone);
        CHECK_EQUAL(f.getTone(), (bool)tone);
        f.setDrive(7.0f);
        for(float c : levels){
          f.reset();
          float y = 0;
          for(int n = 0; n < 2000; ++n)
            y = f.process(c);
          if(tone)
            CHECK_CLOSE(y, f.shape(c), 1e-5f);
          else
            CHECK_EQUAL(y, f.shape(c));
        }
      }
      f.setTone(true);
      f.setDrive(1.0f);
    }
    {
      TEST("mean against the exact integral");
      Lcg r;
      float worst = 0;
      for(int i = 0; i < 300000; ++i){
        // centres over +-12 V, steps from 1e-6 to 10 V, both signs
        float a = 24 * r.next() - 12;
        float d = powf(10.0f, -6 + 7 * r.next()) * (r.next() < 0.5f ? -1 : 1);
        float b = a - d;
        worst = std::max(worst, fabsf(Folder259::foldMean(a, b) - (float)exactMean(a, b)));
      }
      debugMessage("mean error", worst);
      CHECK(worst < 5e-5f);
      // a zero step is the curve; short steps across every threshold are
      // exact, where a midpoint would be off by the change of slope / 8
      bool same = true;
      for(float v = -12; v <= 12; v += 0.013f)
        same = same && Folder259::foldMean(v, v) == Folder259::fold(v);
      CHECK(same);
      const float steps[] = {1e-6f, 1e-4f, 1e-2f};
      for(int k = 0; k < 5; ++k){
        for(float d : steps){
          for(float s : {1.0f, -1.0f}){
            float a = s * Folder259::T[k] + 0.3f * d, b = s * Folder259::T[k] - 0.7f * d;
            CHECK_CLOSE(Folder259::foldMean(a, b), (float)exactMean(a, b), 3e-5f);
          }
        }
      }
    }
    {
      TEST("tone pole");
      // small signal, the plain fold at unity gain: the pole alone
      f.setAntialiasing(false);
      CHECK_EQUAL(f.getAntialiasing(), false);
      f.setDrive(0.05f);
      const int N = 4800;
      static float y[N];
      const int cyc[3] = {10, 133, 1000}; // 100 Hz, 1.33 kHz, 10 kHz
      double gains[3];
      for(int j = 0; j < 3; ++j){
        f.reset();
        for(int n = 0; n < N; ++n)
          f.process((float)sin(2 * M_PI * cyc[j] * n / (double)N));
        for(int n = 0; n < N; ++n)
          y[n] = f.process((float)sin(2 * M_PI * cyc[j] * n / (double)N));
        // the drive's 0.05 V is 0.05 out at unity
        gains[j] = 10 * log10(harmonic(y, N, cyc[j], 1) / (0.05 * 0.05 * N / 2.0));
      }
      debugMessage("tone dB at 100, 1330, 10000 Hz", (float)gains[0], (float)gains[1], (float)gains[2]);
      CHECK(fabs(gains[0] + 0.024) < 0.02);
      CHECK(fabs(gains[1] + 3.0103) < 0.02);
      // the TPT pole has a zero at Nyquist: below the analog pole's -17.6 dB
      CHECK(gains[2] < -17.6);
      CHECK(gains[2] > -19.5);
      f.setAntialiasing(true);
      f.setDrive(1.0f);
    }
    {
      TEST("drive, block call and reset");
      Lcg r;
      float in[257], out[257], drive[257], ref[257];
      for(int i = 0; i < 257; ++i){
        in[i] = (r.next() - 0.5f) * (i < 128 ? 0.002f : 2.0f) + (i < 128 ? 0.3f : 0.0f);
        drive[i] = 0.5f + 9.5f * r.next();
      }
      for(int on = 0; on < 2; ++on){
        f.setAntialiasing(on);
        for(int tone = 0; tone < 2; ++tone){
          f.setTone(tone);
          f.setDrive(4.0f);
          f.reset();
          f.process(in, out, 100);
          f.process(in + 100, out + 100, 157);
          f.reset();
          bool same = true;
          for(int i = 0; i < 257; ++i)
            same = same && f.process(in[i]) == out[i];
          CHECK(same);
          // the per-sample drive, against setDrive sample by sample
          f.reset();
          f.process(in, out, drive, 257);
          CHECK_EQUAL(f.getDrive(), 4.0f);
          f.reset();
          for(int i = 0; i < 257; ++i){
            f.setDrive(drive[i]);
            ref[i] = f.process(in[i]);
          }
          same = true;
          for(int i = 0; i < 257; ++i)
            same = same && ref[i] == out[i];
          CHECK(same);
          if(!on && !tone){
            bool plain = true;
            for(int i = 0; i < 257; ++i)
              plain = plain && out[i] == 0.2f * Folder259::fold(drive[i] * in[i]);
            CHECK(plain);
          }
        }
      }
      f.setAntialiasing(true);
      f.setTone(false);
      f.setDrive(1.0f);
      f.process(5.0f);
      f.reset();
      CHECK_EQUAL(f.process(0.0f), 0.0f);
      f.setTone(true);
    }
    {
      TEST("bounded");
      Lcg r;
      for(int on = 0; on < 2; ++on){
        f.setAntialiasing(on);
        f.setTone(false);
        f.setDrive(10.4f);
        f.reset();
        float peak = 0;
        bool finite = true;
        for(int n = 0; n < 48000; ++n){
          float y = f.process((r.next() - 0.5f) * 2.0f);
          peak = std::max(peak, fabsf(y));
          finite = finite && isfinite(y);
        }
        debugMessage("peak at drive 10.4", peak);
        CHECK(finite);
        CHECK(peak <= 1.0f);
      }
      f.setTone(true);
      f.setAntialiasing(true);
      f.setDrive(1.0f);
    }
    {
      TEST("ADAA lowers aliasing");
      f.setTone(false);
      const float drives[3] = {2.0f, 5.0f, 10.0f};
      for(float d : drives){
        f.setDrive(d);
        f.setAntialiasing(true);
        double on = aliasDb(f);
        f.setAntialiasing(false);
        double off = aliasDb(f);
        debugMessage("alias dB adaa/naive at drive", d, (float)on, (float)off);
        CHECK(on < off - 4);
      }
      f.setAntialiasing(true);
      f.setTone(true);
    }
    Folder259::destroy(fp);
  }
};
