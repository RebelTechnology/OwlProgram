#include "TestPatch.hpp"
#include "DiodeLadder.h"
#include <complex>

/*
 * Unit test for DiodeLadder (DiodeLadder.h).
 *
 * At small signal the response, by Goertzel on the impulse response, is the
 * analog prototype's through the bilinear transform within 0.02 dB, its
 * tuning solved here in double by bisection (not by the block's table),
 * with and without the feedback highpass; the passband is unity with the
 * highpass and 1 / (1 + 17 r) without. Self-oscillation sits on the cutoff
 * within 2 cents, with and without the highpass; at 2 kHz with the
 * highpass the onset falls between r = 1.1 and 1.15 (the prototype's
 * 1.115), and r = 0.98 rings down. Huge, noisy input with full drive and
 * resonance and a random cutoff per sample stays finite and bounded. Output
 * does not depend on the block length (per-block and modulated forms), and
 * reset() gives a fresh filter. With the resonance compensation and the
 * highpass in, r = 0.97 rings down and 1.03 oscillates from 60 Hz to 8 kHz.
 *
 * The high-quality mode: the response is the prototype's at twice the rate
 * within 0.02 dB up to 15 kHz (the halfbands flat there), the oscillation on
 * the cutoff within 3 cents (2.1 at 6.5 kHz and r = 1.5), a 3.5 kHz tone through a 5 kHz cutoff at drive
 * 4 aliases at least 10 dB less than at 1x, and the bounds, the block
 * length independence and reset() hold as at 1x.
 */
class DiodeLadderTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  typedef std::complex<double> cd;

  // the prototype's poles, as DiodeLadder.h gives them, from S^4 + 8 S^3 +
  // 20 S^2 + 16 S + 2
  static double phaseSum(double x){
    static const double p[4] = {0.152240934977427, 1.234633135269821,
                                2.765366864730180, 3.847759065022573};
    double s = 0;
    for(int i = 0; i < 4; ++i)
      s += atan(x / p[i]);
    return s;
  }

  static double ratio(double q){
    double lo = 1e-6, hi = 1e6;
    double target = M_PI + atan(q);
    for(int i = 0; i < 200; ++i){
      double mid = sqrt(lo * hi);
      (phaseSum(mid) < target ? lo : hi) = mid;
    }
    return sqrt(lo * hi);
  }

  // |H| of the prototype through the bilinear transform at f Hz, at rate fs
  static double response(double fc, double r, double fh, double f, double fs = SR){
    double wc = tan(M_PI * fc / fs), h = tan(M_PI * fh / fs);
    double a = wc / ratio(h / wc);
    cd s(0, tan(M_PI * f / fs));
    cd S = s / a;
    cd D = (((S + 8.0) * S + 20.0) * S + 16.0) * S + 2.0;
    cd H = 2.0 * (s + h) / (D * (s + h) + 2.0 * 17.0 * r * s);
    return abs(H);
  }

  static double goertzel(const float* x, size_t n, double f){
    cd acc = 0;
    for(size_t i = 0; i < n; ++i)
      acc += (double)x[i] * std::polar(1.0, -2 * M_PI * f * i / SR);
    return abs(acc);
  }

  static void kick(DiodeLadder& d, float* y, size_t n, float amp){
    d.reset();
    float* x = new float[n]();
    x[0] = amp;
    d.process(x, y, n);
    delete[] x;
  }

  // frequency of y by rising zero crossings, interpolated
  static float frequency(const float* y, size_t n){
    double first = -1, last = -1;
    int count = 0;
    for(size_t i = 1; i < n; ++i){
      if(y[i - 1] < 0 && y[i] >= 0){
        double t = i - 1 + y[i - 1] / (y[i - 1] - y[i]);
        if(first < 0)
          first = t;
        last = t;
        ++count;
      }
    }
    return count > 1 ? (float)((count - 1) * SR / (last - first)) : 0;
  }

  static float rms(const float* y, size_t n){
    double s = 0;
    for(size_t i = 0; i < n; ++i)
      s += (double)y[i] * y[i];
    return sqrtf(s / n);
  }

  static float cents(float f, float ref){
    return 1200 * log2f(f / ref);
  }

  DiodeLadderTestPatch(){
    const size_t N = 48000;
    float* y = new float[N];
    {
      TEST("response");
      const float points[][3] = {
        {100, 0, 150}, {500, 0.9f, 150}, {1000, 0.5f, 150}, {4000, 0.9f, 150},
        {12000, 0.9f, 150}, {200, 0.9f, 0}, {2000, 0.5f, 0}, {8000, 0.9f, 0}};
      const float freqs[] = {40, 150, 400, 1000, 1900, 3000, 4100, 7000, 11000, 15000};
      DiodeLadder d(SR);
      float worst = 0;
      for(auto& p : points){
        d.setCutoff(p[0]);
        d.setResonance(p[1]);
        d.setFeedbackHighpass(p[2]);
        kick(d, y, N, 1e-3f);
        for(float f : freqs){
          double ref = response(p[0], p[1], p[2], f);
          if(ref < 1e-3) // 60 dB down: the float32 floor of the IR's tail
            continue;
          float err = fabsf(20 * log10f(goertzel(y, N, f) / 1e-3 / ref));
          worst = max(worst, err);
          CHECK(err < 0.02f);
        }
      }
      debugMessage("response worst dB", worst);
    }
    {
      TEST("passband");
      DiodeLadder d(SR);
      float* dc = new float[N];
      for(size_t i = 0; i < N; ++i)
        dc[i] = 1e-3f;
      d.setCutoff(1000);
      d.setResonance(0.9f);
      d.process(dc, y, N);
      CHECK_CLOSE(y[N - 1] / 1e-3f, 1.0f, 1e-3f);
      d.setFeedbackHighpass(0);
      d.setResonance(0.5f);
      d.reset();
      d.process(dc, y, N);
      CHECK_CLOSE(y[N - 1] / 1e-3f, 1.0f / 9.5f, 1e-4f);
      delete[] dc;
    }
    {
      TEST("self-oscillation pitch");
      const float points[][3] = {
        {50, 1.2f, 0}, {200, 1.2f, 0}, {1000, 1.2f, 0}, {5000, 1.2f, 0},
        {1000, 1.5f, 150}, {2000, 1.25f, 150}, {6500, 1.5f, 150}};
      DiodeLadder d(SR);
      float* buf = new float[3 * N];
      for(auto& p : points){
        d.setCutoff(p[0]);
        d.setResonance(p[1]);
        d.setFeedbackHighpass(p[2]);
        kick(d, buf, 3 * N, 0.5f);
        float f = frequency(buf + 2 * N, N);
        float c = cents(f, p[0]);
        debugMessage("cutoff, Hz, cents", p[0], f, c);
        CHECK(fabsf(c) < 2);
        CHECK(rms(buf + 2 * N, N) > 0.01f);
      }
      delete[] buf;
    }
    {
      TEST("onset");
      DiodeLadder d(SR);
      d.setCutoff(2000);
      float* buf = new float[2 * N];
      d.setResonance(1.1f);
      kick(d, buf, 2 * N, 0.5f);
      float a = rms(buf + N / 2, N / 2), b = rms(buf + 3 * N / 2, N / 2);
      CHECK(b < 0.5f * a);
      d.setResonance(1.15f);
      kick(d, buf, 2 * N, 0.5f);
      a = rms(buf + N / 2, N / 2);
      b = rms(buf + 3 * N / 2, N / 2);
      CHECK(b > 0.01f && b > 0.9f * a);
      // the 303 at full resonance rings down
      d.setResonance(0.98f);
      for(float fc : {250.0f, 1000.0f, 16000.0f}){
        d.setCutoff(fc);
        kick(d, buf, N, 0.5f);
        float peak = 0;
        for(size_t i = 0; i < N; ++i)
          peak = max(peak, fabsf(buf[i]));
        CHECK(rms(buf + N - 4800, 4800) < 1e-4f * peak);
      }
      delete[] buf;
    }
    {
      TEST("compensated onset");
      // r = 1 the onset at every cutoff, with the highpass in: 0.97 rings
      // down, 1.03 oscillates (at a low level, so near the onset); at 1x
      // and 2x
      DiodeLadder d(SR);
      d.setResonanceCompensation(true);
      CHECK(d.isResonanceCompensated());
      float* buf = new float[4 * N];
      for(int hq = 0; hq < 2; ++hq){
        d.setHighQuality(hq);
        for(float fc : {60.0f, 150.0f, 400.0f, 1000.0f, 2000.0f, 8000.0f}){
          d.setCutoff(fc);
          d.setResonance(0.97f);
          kick(d, buf, 4 * N, 0.5f);
          float a = rms(buf, N / 4), b = rms(buf + 3 * N, N);
          debugMessage("0.97: cutoff, early, late", fc, a, b);
          CHECK(a > 0 && b < 0.01f * a);
          d.setResonance(1.03f);
          kick(d, buf, 4 * N, 0.5f);
          a = rms(buf + N, N);
          b = rms(buf + 3 * N, N);
          debugMessage("1.03: cutoff, early, late", fc, a, b);
          CHECK(b > 1e-3f && b > 0.9f * a);
        }
      }
      delete[] buf;
    }
    {
      TEST("high quality response");
      const float points[][3] = {
        {100, 0, 150}, {1000, 0.5f, 150}, {4000, 0.9f, 150}, {12000, 0.9f, 150},
        {2000, 0.5f, 0}, {8000, 0.9f, 0}};
      const float freqs[] = {40, 150, 400, 1000, 1900, 3000, 4100, 7000, 11000, 15000};
      DiodeLadder d(SR);
      d.setHighQuality(true);
      CHECK(d.isHighQuality());
      float worst = 0;
      for(auto& p : points){
        d.setCutoff(p[0]);
        d.setResonance(p[1]);
        d.setFeedbackHighpass(p[2]);
        kick(d, y, N, 1e-3f);
        for(float f : freqs){
          double ref = response(p[0], p[1], p[2], f, 2 * SR);
          if(ref < 1e-3)
            continue;
          float err = fabsf(20 * log10f(goertzel(y, N, f) / 1e-3 / ref));
          worst = max(worst, err);
          CHECK(err < 0.02f);
        }
      }
      debugMessage("high quality response worst dB", worst);
    }
    {
      TEST("high quality self-oscillation and aliasing");
      const float points[][3] = {{50, 1.2f, 0}, {1000, 1.2f, 0}, {1000, 1.5f, 150}, {6500, 1.5f, 150}};
      DiodeLadder d(SR);
      d.setHighQuality(true);
      float* buf = new float[3 * N];
      for(auto& p : points){
        d.setCutoff(p[0]);
        d.setResonance(p[1]);
        d.setFeedbackHighpass(p[2]);
        kick(d, buf, 3 * N, 0.5f);
        float f = frequency(buf + 2 * N, N);
        float c = cents(f, p[0]);
        debugMessage("hq cutoff, Hz, cents", p[0], f, c);
        CHECK(fabsf(c) < 3);
        CHECK(rms(buf + 2 * N, N) > 0.01f);
      }
      // a tone on a bin (3515.625 Hz, 75 periods in 1024), so the power off
      // its harmonics is the aliasing's
      const size_t n = 1024;
      const float f0 = 75 * SR / n;
      float alias[2];
      for(int hq = 0; hq < 2; ++hq){
        DiodeLadder a(SR);
        a.setHighQuality(hq);
        a.setCutoff(5000);
        a.setResonance(0.95f);
        a.setDrive(4);
        for(size_t i = 0; i < 2 * N; ++i)
          buf[i] = 0.5f * sinf(2 * M_PI * f0 * (i % n) / SR);
        a.process(buf, buf, 2 * N);
        const float* seg = buf + 2 * N - n;
        double on = 0, off = 0;
        for(size_t k = 1; k < n / 2; ++k){
          cd acc = 0;
          for(size_t i = 0; i < n; ++i)
            acc += (double)seg[i] * std::polar(1.0, -2 * M_PI * k * i / n);
          (k % 75 == 0 ? on : off) += norm(acc);
        }
        alias[hq] = 10 * log10f(off / on);
      }
      debugMessage("alias dB at 1x, 2x", alias[0], alias[1]);
      CHECK(alias[1] < alias[0] - 10);
      delete[] buf;
    }
    {
      TEST("bounded");
      DiodeLadder d(SR);
      d.setResonance(DiodeLadder::MAX_RESONANCE);
      d.setDrive(10);
      float* x = new float[N];
      float* hz = new float[N];
      uint32_t seed = 1;
      for(size_t i = 0; i < N; ++i){
        seed = seed * 1664525u + 1013904223u;
        x[i] = 100.0f * ((seed >> 8) / 8388608.0f - 1.0f);
        seed = seed * 1664525u + 1013904223u;
        hz[i] = 20.0f * powf(1000.0f, (seed >> 8) / 16777216.0f);
      }
      for(int hq = 0; hq < 2; ++hq){
        d.setHighQuality(hq);
        d.process(x, y, hz, N);
        float peak = 0;
        bool finite = true;
        for(size_t i = 0; i < N; ++i){
          finite = finite && isfinite(y[i]);
          peak = max(peak, fabsf(y[i]));
        }
        CHECK(finite);
        CHECK(peak < 4);
        debugMessage("bounded peak", peak);
      }
      delete[] x;
      delete[] hz;
    }
    {
      TEST("block length and reset");
      const size_t n = 4096;
      float* x = new float[n];
      float* hz = new float[n];
      float* ref = new float[n];
      float* out = new float[n];
      for(size_t i = 0; i < n; ++i){
        x[i] = 0.4f * sinf(2 * M_PI * 110 * i / SR) + 0.2f * sinf(2 * M_PI * 1770 * i / SR);
        hz[i] = 300 + 2000 * (float)i / n;
      }
      for(int hq = 0; hq < 2; ++hq){
        DiodeLadder* d = DiodeLadder::create(SR);
        d->setHighQuality(hq);
        d->setResonance(0.9f);
        d->setDrive(3);
        d->setCutoff(800);
        d->process(x, ref, n);
        for(size_t len : {1, 7, 32, 100}){
          d->reset();
          for(size_t i = 0; i < n; i += len)
            d->process(x + i, out + i, min(len, n - i));
          bool same = true;
          for(size_t i = 0; i < n; ++i)
            same = same && out[i] == ref[i];
          CHECK(same);
        }
        d->reset();
        d->process(x, ref, hz, n);
        for(size_t len : {8, 32, 128}){
          d->reset();
          for(size_t i = 0; i < n; i += len)
            d->process(x + i, out + i, hz + i, min(len, n - i));
          bool same = true;
          for(size_t i = 0; i < n; ++i)
            same = same && out[i] == ref[i];
          CHECK(same);
        }
        CHECK_EQUAL(d->getCutoff(), hz[n - DiodeLadder::SUBBLOCK]);
        DiodeLadder::destroy(d);
      }
      delete[] x;
      delete[] hz;
      delete[] ref;
      delete[] out;
    }
    delete[] y;
  }
};
