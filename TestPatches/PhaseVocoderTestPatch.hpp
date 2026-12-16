#include "TestPatch.hpp"
#include "PhaseVocoder.h"

/*
 * Unit test for PhaseVocoder, against known answers on host (KissFFT):
 * - latency: an impulse comes out exactly N samples later;
 * - identity resynthesis (ratio 1, no freeze, blur or morph): noise comes
 *   back delayed by N within -120 dB (measured -138 to -140 dB) at
 *   N = 512 to 4096;
 * - pitch shift: a sine at 220 Hz or 1 kHz, ratios 0.3 to 3, within
 *   0.01 cent of f0 times the ratio (the task's bound is a cent; measured
 *   at most 0.0035), at a level within 3 dB of the input's;
 * - fractional shift: a 1 kHz sine at ratios 0.3 to 3 at its level within
 *   0.001 dB (measured 0.00014) with the power off it below -85 dB
 *   (measured -85.9 to -99.4: no hop-rate sidebands; a whole-bin move
 *   leaves them at about -45 dB); C4's harmonics 1-16 at ratios 0.5 to 2,
 *   below -80 dB (-82.3 to -90.1); a ratio gliding 1 to 1.12 keeps the
 *   sine's level in 10 ms windows within 0.08 dB (+-0.06); a ratio
 *   smoothed back to 1 keeps C4's level within 1 dB as the exact path takes
 *   over (measured -0.47; turned in one frame, the drifted phase dipped it
 *   by up to 3.9 dB);
 * - the same harmonics held under blur 0.5 s (ratio 1: below -87 dB,
 *   measured -89.1; ratio 1.498: below -80, -82.6), morphed half-way to a
 *   capture of a brighter version (below -85, -90.3) and frozen (below -85,
 *   -87.6): the propagated-phase synthesis keeps each partial's lobe whole;
 * - freeze: a two-tone spectrum held within 0.05 dB per tone for 2 s while
 *   the input plays another tone, which stays out (below -100 dB), and
 *   back on release; a frozen sine at its own pitch;
 * - morph: log-magnitude (geometric-mean) levels and linear frequencies
 *   between the live input and a capture;
 * - blur: the tail after the input stops decays at the set time constant,
 *   at the tone's pitch; without blur, silence a frame after it;
 * - the block size, in-place processing and the per-sample call don't
 *   change the output; noise through every mode stays finite and bounded;
 *   reset clears the audio.
 */
class PhaseVocoderTestPatch : public TestPatch {
public:
  static constexpr float FS = 48000;
  static const size_t LEN = 144000;
  float* in;
  float* out;
  float* ref;

  static void sine(float* x, size_t len, double f, float a){
    for(size_t n = 0; n < len; ++n)
      x[n] = a * (float)sin(2 * M_PI * f * (double)n / FS);
  }

  static void noise(float* x, size_t len, float a){
    uint32_t state = 1;
    for(size_t n = 0; n < len; ++n){
      state = state * 1664525u + 1013904223u;
      x[n] = a * (float)(int32_t)state * (1.0f / 2147483648.0f);
    }
  }

  static void render(PhaseVocoder* pv, const float* x, float* y, size_t len, size_t block = 32){
    for(size_t n = 0; n < len; n += block){
      size_t m = min(block, len - n);
      pv->process(FloatArray((float*)x + n, m), FloatArray(y + n, m));
    }
  }

  /** Frequency in Hz of x[from, to) from its rising zero crossings, interpolated */
  static double frequency(const float* x, size_t from, size_t to){
    double first = -1, last = -1;
    int count = 0;
    for(size_t i = from + 1; i < to; ++i){
      if(x[i - 1] < 0 && x[i] >= 0){
        double t = (i - 1) + x[i - 1] / (double)(x[i - 1] - x[i]);
        if(first < 0)
          first = t;
        last = t;
        count++;
      }
    }
    return count > 1 ? (count - 1) * (double)FS / (last - first) : 0;
  }

  static double cents(double f, double ref){
    return 1200 * log2(f / ref);
  }

  static double rms(const float* x, size_t from, size_t to){
    double s = 0;
    for(size_t i = from; i < to; ++i)
      s += (double)x[i] * x[i];
    return sqrt(s / (to - from));
  }

  /** Amplitude of the f Hz component of x[from, to), Hann-windowed */
  static double level(const float* x, size_t from, size_t to, double f){
    double re = 0, im = 0, ws = 0;
    for(size_t i = from; i < to; ++i){
      double w = 0.5 - 0.5 * cos(2 * M_PI * (i - from) / (to - from));
      re += w * x[i] * cos(2 * M_PI * f * i / FS);
      im -= w * x[i] * sin(2 * M_PI * f * i / FS);
      ws += w;
    }
    return 2 * sqrt(re * re + im * im) / ws;
  }

  static double db(double a){
    return 20 * log10(a + 1e-30);
  }

  /** x[n] = sum over k = 1..K of a / k^e sin(2 pi k f0 n / FS) */
  static void harmonics(float* x, size_t len, double f0, int K, float a, double e = 1){
    for(size_t n = 0; n < len; ++n){
      double v = 0;
      for(int k = 1; k <= K; ++k)
        v += sin(2 * M_PI * k * f0 * (double)n / FS) / pow((double)k, e);
      x[n] = a * (float)v;
    }
  }

  /**
   * The power of x[from, from + 16384) off the harmonics 1..K of f0 over the
   * power on them, in dB: on a Hann^3-windowed DFT (main lobe 4 bins either
   * side, sidelobes -125 dB at 10), the bins within 10 (29 Hz) of each
   * harmonic are on, the rest (by Parseval) off. A partial's slow change of
   * level and a frequency off by a fraction of a cent stay on.
   */
  static double offHarmonics(const float* x, size_t from, double f0, int K){
    const size_t L = 16384;
    double* w = new double[L];
    double total = 0;
    for(size_t i = 0; i < L; ++i){
      double h = 0.5 - 0.5 * cos(2 * M_PI * i / L);
      w[i] = h * h * h * x[from + i];
      total += w[i] * w[i];
    }
    total *= L;
    double on = 0;
    long last = -1;
    for(int k = 1; k <= K; ++k){
      long c = lround(k * f0 * L / FS);
      for(long b = max(c - 10, last + 1); b <= c + 10 && b < (long)L / 2; ++b){
        double re = 0, im = 0;
        for(size_t i = 0; i < L; ++i){
          double ph = 2 * M_PI * (double)b * (double)i / L;
          re += w[i] * cos(ph);
          im -= w[i] * sin(ph);
        }
        on += 2 * (re * re + im * im);
        last = b;
      }
    }
    delete[] w;
    return 10 * log10(fmax(total - on, 1e-300) / on);
  }

  PhaseVocoderTestPatch(){
    in = new float[LEN];
    out = new float[LEN];
    ref = new float[LEN];
    {
      TEST("create");
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      CHECK_EQUAL((int)pv->getFftSize(), 1024);
      CHECK_EQUAL((int)pv->getHopSize(), 256);
      CHECK_EQUAL((int)pv->getLatency(), 1024);
      CHECK_EQUAL(pv->getRatio(), 1.0f);
      pv->setRatio(10);
      CHECK_EQUAL(pv->getRatio(), 4.0f);
      pv->setRatio(0.1f);
      CHECK_EQUAL(pv->getRatio(), 0.25f);
      pv->setMorph(2);
      CHECK_EQUAL(pv->getMorph(), 1.0f);
      pv->setMorph(-1);
      CHECK_EQUAL(pv->getMorph(), 0.0f);
      CHECK_EQUAL(pv->getBlurCoefficient(), 0.0f);
      pv->setBlur(0.1f);
      CHECK_CLOSE(pv->getBlurCoefficient(), expf(-256.0f / 4800), 1e-6f);
      CHECK(!pv->hasCapture());
      PhaseVocoder::destroy(pv);
    }
    {
      TEST("latency");
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      for(size_t n = 0; n < 8192; ++n)
        in[n] = n == 1000 ? 1.0f : 0.0f;
      render(pv, in, out, 8192);
      size_t peak = 0;
      for(size_t n = 0; n < 8192; ++n)
        if(fabsf(out[n]) > fabsf(out[peak]))
          peak = n;
      CHECK_EQUAL((int)peak, 1000 + 1024);
      CHECK_CLOSE(out[peak], 1.0f, 1e-5f);
      PhaseVocoder::destroy(pv);
    }
    {
      TEST("identity");
      static const size_t sizes[][2] = {{1024, 256}, {512, 128}, {2048, 256}, {4096, 1024}};
      noise(in, 96000, 0.5f);
      for(auto& s : sizes){
        PhaseVocoder* pv = PhaseVocoder::create(FS, s[0], s[1]);
        render(pv, in, out, 96000);
        size_t N = pv->getLatency();
        double e = 0, r = 0;
        for(size_t n = 2 * N; n < 96000; ++n){
          double d = out[n] - in[n - N];
          e += d * d;
          r += (double)in[n - N] * in[n - N];
        }
        double err = 10 * log10(e / r);
        CHECK(err < -120);
        if(err >= -120)
          debugMessage("identity error dB, N", (float)err, (float)N);
        PhaseVocoder::destroy(pv);
      }
    }
    {
      TEST("pitch shift");
      static const double ratios[] = {1.4983070768766815, 2, 0.5, 0.7491535384383408, 3, 0.3};
      for(double f0 : {220.0, 1000.0}){
        sine(in, 96000, f0, 0.5f);
        for(double r : ratios){
          PhaseVocoder* pv = PhaseVocoder::create(FS);
          pv->setRatio((float)r);
          render(pv, in, out, 96000);
          double c = cents(frequency(out, 24000, 96000), f0 * r);
          CHECK(fabs(c) < 0.01);
          if(fabs(c) >= 0.01)
            debugMessage("cents off, f0, ratio", (float)c, (float)f0, (float)r);
          double g = db(rms(out, 24000, 96000) / rms(in, 24000, 96000));
          CHECK(g > -3 && g < 0.5);
          PhaseVocoder::destroy(pv);
        }
      }
    }
    {
      TEST("fractional shift: no hop-rate sidebands");
      // a sine, and C4's harmonics 1-16 (partials 5.6 bins apart), moved:
      // the power off the moved partials, from 0.5 s to 2 s
      static const double ratios[] = {1.4983070768766815, 2, 0.5, 0.7491535384383408, 3, 0.3};
      sine(in, 96000, 1000, 0.5f);
      for(double r : ratios){
        PhaseVocoder* pv = PhaseVocoder::create(FS);
        pv->setRatio((float)r);
        render(pv, in, out, 96000);
        double off = offHarmonics(out, 30000, 1000 * r, 1);
        double g = db(level(out, 24000, 96000, 1000 * r) / 0.5);
        CHECK(off < -85);
        CHECK(fabs(g) < 0.001);
        if(off >= -85 || fabs(g) >= 0.001)
          debugMessage("sine off dB, level dB, ratio", (float)off, (float)g, (float)r);
        PhaseVocoder::destroy(pv);
      }
      harmonics(in, 96000, 261.6256, 16, 0.05f);
      for(double r : {1.4983070768766815, 2.0, 0.7491535384383408, 0.5}){
        PhaseVocoder* pv = PhaseVocoder::create(FS);
        pv->setRatio((float)r);
        render(pv, in, out, 96000);
        double off = offHarmonics(out, 30000, 261.6256 * r, 16);
        CHECK(off < -80);
        if(off >= -80)
          debugMessage("harmonics off dB, ratio", (float)off, (float)r);
        PhaseVocoder::destroy(pv);
      }
    }
    {
      TEST("blur, morph and freeze on a held harmonic tone");
      harmonics(in, 96000, 261.6256, 16, 0.05f);
      for(double r : {1.0, 1.4983070768766815}){
        PhaseVocoder* pv = PhaseVocoder::create(FS);
        pv->setRatio((float)r);
        pv->setBlur(0.5f);
        render(pv, in, out, 96000);
        double off = offHarmonics(out, 60000, 261.6256 * r, 16);
        double want = r == 1 ? -87 : -80;
        CHECK(off < want);
        if(off >= want)
          debugMessage("blur off dB, ratio", (float)off, (float)r);
        PhaseVocoder::destroy(pv);
      }
      // captured at 1/k, then played at 1/k^2, morphed half-way; frozen
      harmonics(in, 24000, 261.6256, 16, 0.05f);
      harmonics(ref, 96000, 261.6256, 16, 0.05f, 2);
      for(size_t n = 24000; n < 96000; ++n)
        in[n] = ref[n];
      for(int mode = 0; mode < 2; ++mode){
        PhaseVocoder* pv = PhaseVocoder::create(FS);
        for(size_t n = 0; n < 96000; n += 32){
          if(n == 14400){
            if(mode)
              pv->setFrozen(true);
            else
              pv->capture();
          }
          if(n == 24000 && !mode)
            pv->setMorph(0.5f);
          pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
        }
        double off = offHarmonics(out, 60000, 261.6256, 16);
        CHECK(off < -85);
        if(off >= -85)
          debugMessage("off dB, frozen", (float)off, (float)mode);
        PhaseVocoder::destroy(pv);
      }
    }
    {
      TEST("a gliding ratio: no ripple as the move passes half-bins");
      // 1 kHz, ratio 1 to 1.12 over 1.5 s (the move passes 21 half-bins):
      // the level in 10 ms windows
      sine(in, 96000, 1000, 0.5f);
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      for(size_t n = 0; n < 96000; n += 32){
        double t = n < 24000 ? 0 : (n - 24000) / 72000.0;
        pv->setRatio((float)(1 + 0.12 * t));
        pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
      }
      double lo = 1e9, hi = -1e9;
      for(size_t n = 30000; n + 480 <= 96000; n += 480){
        double l = db(rms(out, n, n + 480) * sqrt(2.0) / 0.5);
        lo = min(lo, l);
        hi = max(hi, l);
      }
      CHECK(lo > -0.08 && hi < 0.08);
      if(lo <= -0.08 || hi >= 0.08)
        debugMessage("glide level dB from, to", (float)lo, (float)hi);
      PhaseVocoder::destroy(pv);
    }
    {
      TEST("a ratio returning to 1: no dip as the exact path takes over");
      // C4 at ratios 1.3 to 1.96 for 1 s, then smoothed back to 1 as a synth's
      // pitch is (x0.7 every 64 samples, 1 once within 1e-5, 37 to 43 ms
      // on), the return at four points of the hop: the level in 10 ms
      // windows 30 to 190 ms on, past the glide's own (a fall of 30% a
      // block, which no frame-by-frame resynthesis keeps level through),
      // whatever phase the shifted tone had drifted to
      double lo = 1e9;
      for(double r0 : {1.3, 1.5, 1.7, 1.96}){
        for(size_t at : {48000, 48064, 48128, 48192}){
          sine(in, 60000, 261.6256, 0.5f);
          PhaseVocoder* pv = PhaseVocoder::create(FS);
          double r = r0;
          for(size_t n = 0; n < 60000; n += 64){
            if(n >= at)
              r = 1 + (r - 1) * 0.7;
            pv->setRatio(fabs(r - 1) < 1e-5 ? 1.0f : (float)r);
            pv->process(FloatArray(in + n, 64), FloatArray(out + n, 64));
          }
          for(size_t n = at + 1440; n + 480 <= at + 9600; n += 240)
            lo = min(lo, db(rms(out, n, n + 480) * sqrt(2.0) / 0.5));
          PhaseVocoder::destroy(pv);
        }
      }
      CHECK(lo > -1);
      if(lo <= -1)
        debugMessage("return to 1: lowest level dB", (float)lo);
    }
    {
      TEST("freeze holds a spectrum");
      // 700 Hz at 0.3 and 2300 Hz at 0.1 for 1 s, then 1500 Hz at 0.4; frozen at
      // 0.75 s, released at 2.5 s
      for(size_t n = 0; n < LEN; ++n){
        double t = n / (double)FS;
        in[n] = n < 48000 ? (float)(0.3 * sin(2 * M_PI * 700 * t) + 0.1 * sin(2 * M_PI * 2300 * t))
                          : (float)(0.4 * sin(2 * M_PI * 1500 * t));
      }
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      for(size_t n = 0; n < LEN; n += 32){
        if(n == 36000)
          pv->setFrozen(true);
        if(n == 120000)
          pv->setFrozen(false);
        pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
      }
      CHECK(pv->hasCapture());
      for(size_t from : {60000, 84000, 108000}){
        CHECK(fabs(db(level(out, from, from + 9600, 700) / 0.3)) < 0.05);
        CHECK(fabs(db(level(out, from, from + 9600, 2300) / 0.1)) < 0.05);
        CHECK(db(level(out, from, from + 9600, 1500)) < -100);
      }
      // released: the live input again
      CHECK(fabs(db(level(out, 132000, 141600, 1500) / 0.4)) < 0.05);
      CHECK(db(level(out, 132000, 141600, 700)) < -100);
      PhaseVocoder::destroy(pv);

      // a frozen sine keeps its pitch and level after the input stops
      pv = PhaseVocoder::create(FS);
      sine(in, 48000, 1000, 0.5f);
      for(size_t n = 48000; n < 96000; ++n)
        in[n] = 0;
      for(size_t n = 0; n < 96000; n += 32){
        if(n == 36000)
          pv->setFrozen(true);
        pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
      }
      CHECK(fabs(cents(frequency(out, 60000, 96000), 1000)) < 0.01);
      CHECK(fabs(db(rms(out, 60000, 96000) / rms(in, 0, 48000))) < 0.05);
      PhaseVocoder::destroy(pv);
    }
    {
      TEST("morph");
      // capture 1 kHz at 0.5, play 1 kHz at 0.125: m = 0.5 gives their geometric mean
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      sine(in, 48000, 1000, 0.5f);
      sine(in + 48000, 48000, 1000, 0.125f);
      for(size_t n = 0; n < 96000; n += 32){
        if(n == 36000)
          pv->capture();
        if(n == 48000)
          pv->setMorph(0.5f);
        pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
      }
      CHECK(fabs(db(level(out, 60000, 96000, 1000) / 0.25)) < 0.1);
      PhaseVocoder::destroy(pv);
      // capture 1000 Hz, play 1010 Hz: the frequency moves linearly
      for(float m : {0.25f, 0.5f, 0.75f}){
        pv = PhaseVocoder::create(FS);
        sine(in, 48000, 1000, 0.5f);
        sine(in + 48000, 48000, 1010, 0.5f);
        for(size_t n = 0; n < 96000; n += 32){
          if(n == 36000)
            pv->capture();
          if(n == 48000)
            pv->setMorph(m);
          pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
        }
        CHECK(fabs(cents(frequency(out, 60000, 96000), 1010 - 10 * m)) < 0.01);
        CHECK(fabs(db(rms(out, 60000, 96000) / rms(in, 0, 48000))) < 0.2);
        PhaseVocoder::destroy(pv);
      }
      // m = 1 plays the capture, not the input
      pv = PhaseVocoder::create(FS);
      sine(in, 48000, 1000, 0.5f);
      sine(in + 48000, 48000, 2000, 0.5f);
      for(size_t n = 0; n < 96000; n += 32){
        if(n == 36000)
          pv->capture();
        if(n == 48000)
          pv->setMorph(1);
        pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
      }
      CHECK(fabs(db(level(out, 60000, 96000, 1000) / 0.5)) < 0.05);
      CHECK(db(level(out, 60000, 96000, 2000)) < -100);
      PhaseVocoder::destroy(pv);
    }
    {
      TEST("blur");
      sine(in, 48000, 1000, 0.5f);
      for(size_t n = 48000; n < 96000; ++n)
        in[n] = 0;
      const size_t stop = 48000 + 1024;
      for(float tau : {0.1f, 0.3f}){
        PhaseVocoder* pv = PhaseVocoder::create(FS);
        pv->setBlur(tau);
        render(pv, in, out, 96000);
        // from 0.1 to 0.3 s after the stop: 20 log10(e) 0.2 / tau dB
        double a = db(rms(out, stop + 4800, stop + 5760));
        double b = db(rms(out, stop + 14400, stop + 15360));
        CHECK(fabs((a - b) - 8.685889638 * 0.2 / tau) < 0.5);
        CHECK(fabs(cents(frequency(out, stop + 2400, stop + 14400), 1000)) < 1);
        PhaseVocoder::destroy(pv);
      }
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      render(pv, in, out, 96000);
      // the FFT's rounding in the frames that held the tone's end
      CHECK(db(rms(out, stop, 96000)) < -120);
      CHECK_EQUAL(rms(out, stop + 2048, 96000), 0.0f);
      PhaseVocoder::destroy(pv);
    }
    {
      TEST("block size, in place, per sample");
      noise(in, 48000, 0.3f);
      for(size_t n = 0; n < 48000; ++n)
        in[n] += 0.4f * sinf(2 * M_PI * 440 * n / FS);
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      pv->setRatio(1.5f);
      pv->setBlur(0.05f);
      render(pv, in, ref, 48000, 32);
      for(size_t block : {7, 1000}){
        pv->reset();
        render(pv, in, out, 48000, block);
        float worst = 0;
        for(size_t n = 0; n < 48000; ++n)
          worst = max(worst, fabsf(out[n] - ref[n]));
        CHECK_EQUAL(worst, 0.0f);
      }
      pv->reset();
      for(size_t n = 0; n < 48000; ++n)
        out[n] = in[n];
      for(size_t n = 0; n < 48000; n += 64)
        pv->process(FloatArray(out + n, 64), FloatArray(out + n, 64));
      float worst = 0;
      for(size_t n = 0; n < 48000; ++n)
        worst = max(worst, fabsf(out[n] - ref[n]));
      CHECK_EQUAL(worst, 0.0f);
      pv->reset();
      worst = 0;
      for(size_t n = 0; n < 48000; ++n)
        worst = max(worst, fabsf(pv->process(in[n]) - ref[n]));
      CHECK_EQUAL(worst, 0.0f);
      PhaseVocoder::destroy(pv);
    }
    {
      TEST("noise through every mode, reset");
      noise(in, 96000, 0.5f);
      PhaseVocoder* pv = PhaseVocoder::create(FS);
      bool finite = true;
      float peak = 0;
      for(size_t n = 0; n < 96000; n += 32){
        size_t phase = n / 12000;
        pv->setRatio(phase & 1 ? 1.7f : 0.6f);
        pv->setBlur(phase & 2 ? 0.2f : 0.0f);
        pv->setFrozen(phase == 3 || phase == 4);
        if(phase == 5 && n % 12000 == 0)
          pv->capture();
        pv->setMorph(phase >= 6 ? 0.4f + 0.1f * (phase - 6) : 0.0f);
        pv->process(FloatArray(in + n, 32), FloatArray(out + n, 32));
        for(size_t i = 0; i < 32; ++i){
          finite = finite && isfinite(out[n + i]);
          peak = max(peak, fabsf(out[n + i]));
        }
      }
      CHECK(finite);
      CHECK(peak < 4);
      pv->reset();
      pv->setFrozen(false);
      pv->setMorph(0);
      for(size_t n = 0; n < 4096; ++n)
        in[n] = 0;
      render(pv, in, out, 4096);
      CHECK_EQUAL(rms(out, 0, 4096), 0.0f);
      PhaseVocoder::destroy(pv);
    }
    delete[] in;
    delete[] out;
    delete[] ref;
  }
};
