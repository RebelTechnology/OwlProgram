#include "TestPatch.hpp"
#include "FreqShifter.h"
#include "RandomLFO.h"
#include <complex>

/*
 * Unit test for FreqShifter.h.
 *
 * HilbertTransformer: for cosines on a log grid of 61 frequencies from
 * TRANSITION to 0.5 - TRANSITION of the rate (20 Hz to 23.98 kHz at
 * 48 kHz), the analytic signal I + jQ has its negative frequency at least
 * 60 dB under its positive one (the sideband rejection; -60.6 dB is the
 * design's, at the band's ripple peaks) and a level of 1 within 0.001 dB;
 * at 5 Hz, outside the band, it is not (-22 dB). A frequency shifter's
 * sideband rejection is that same figure: for tones from 20 Hz to 15 kHz,
 * shifted up and down by 7, 137.5 and 2000 Hz with both sidebands in the
 * band, the unwanted sideband is at least 60 dB down and the wanted one
 * keeps the input's level within 0.001 dB.
 *
 * Shift accuracy: the shifted tone's frequency, from its phase over 2 s,
 * is input + shift within 1e-4 Hz, for shifts of 0.5, 7, 137.5, 2000 and
 * -1234.5 Hz, and the phase after a second at 1000 Hz is a whole turn
 * within the increment's rounding; the oscillator is cos and sin within
 * 2e-7 at 100 000 phases. Down by f is up by -f; BOTH is the mean of up
 * and down; a partial shifted below 0 Hz comes back at the reflection. A
 * per-sample shift array matches setShift() bit-exact when constant, and a
 * swept one (through zero) the analytic reference I cos(phi) - Q sin(phi),
 * its phase accumulated from the same increments, within 1e-6. Feedback
 * matches a reference loop round a separate HilbertTransformer exactly,
 * stays bounded on noise at MAX_FEEDBACK in every mode, and dies away
 * after the input stops. Output does not
 * depend on the block length; reset(), the phase, the clamps and the
 * sample rate behave as documented; huge input stays finite.
 */
class FreqShifterTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  typedef std::complex<double> cd;

  // the complex amplitude of the component at f Hz of x over [0, len), by a
  // Hann-windowed correlation in double
  static cd component(const float* re, const float* im, size_t len, double f){
    cd acc = 0;
    double wsum = 0;
    for(size_t n = 0; n < len; ++n){
      double w = 0.5 - 0.5 * cos(2 * M_PI * (n + 0.5) / len);
      cd z(re[n], im ? im[n] : 0.0);
      acc += w * z * std::polar(1.0, -2 * M_PI * f * n / SR);
      wsum += w;
    }
    return acc / wsum;
  }

  static double db(double x){
    return 20 * log10(x);
  }

  // settle samples and analysis samples for a tone of f Hz: the edges have
  // the longest group delay and the closest negative frequency
  static size_t settle(double f){
    return f < 100 ? 2 * (size_t)SR : (size_t)SR / 4;
  }
  static size_t window(double f){
    return f < 100 ? 4 * (size_t)SR : (size_t)SR;
  }

  // the analytic signal's rejection (dB, negative) and level (dB) for a
  // cosine at f Hz
  static void analytic(double f, double& rejection, double& level){
    HilbertTransformer h;
    size_t s = settle(f), w = window(f);
    float* re = new float[w];
    float* im = new float[w];
    for(size_t n = 0; n < s + w; ++n){
      float x = (float)cos(2 * M_PI * f * n / SR), r, q;
      h.process(x, r, q);
      if(n >= s){
        re[n - s] = r;
        im[n - s] = q;
      }
    }
    // relative to the window start
    double pos = abs(component(re, im, w, f));
    double neg = abs(component(re, im, w, -f));
    rejection = db(neg / pos);
    level = db(pos);
    delete[] re;
    delete[] im;
  }

  // a shifter's output for a cosine of p Hz: the levels (dB) at |p + s| and
  // |p - s|, the wanted and unwanted sidebands for UP (swapped for DOWN)
  static void sidebands(FreqShifter& fs, double p, double& wanted, double& unwanted){
    size_t s = settle(p), w = window(p);
    float* out = new float[w];
    for(size_t n = 0; n < s + w; ++n){
      float y = fs.process((float)cos(2 * M_PI * p * n / SR));
      if(n >= s)
        out[n - s] = y;
    }
    double sh = fs.getShift();
    if(fs.getMode() == FreqShifter::DOWN)
      sh = -sh;
    // a real tone: twice the component at the frequency
    wanted = db(2 * abs(component(out, NULL, w, fabs(p + sh))));
    unwanted = db(2 * abs(component(out, NULL, w, fabs(p - sh))));
    delete[] out;
  }

  // the frequency of y (a tone near f Hz) from its phase at the starts of
  // two windows a second apart
  static double frequency(const float* y, size_t len, double f){
    size_t w = len / 2;
    double a = arg(component(y, NULL, w, f));
    double b = arg(component(y + w, NULL, w, f));
    double expected = 2 * M_PI * f * w / SR;
    double d = b - a;
    d += 2 * M_PI * round((expected - d) / (2 * M_PI));
    return d / (2 * M_PI * w / SR);
  }

  // the distance of a phase in turns from a whole turn
  static float offTurn(float turns){
    return min(turns, 1.0f - turns);
  }

  FreqShifterTestPatch(){
    {
      TEST("hilbert rejection over the band");
      double worst = -1e9, lo = 1e9, hi = -1e9;
      double f0 = HilbertTransformer::TRANSITION * SR, f1 = (0.5f - HilbertTransformer::TRANSITION) * SR;
      for(int i = 0; i <= 60; ++i){
        double f = f0 * pow(f1 / f0, i / 60.0);
        double r, l;
        analytic(f, r, l);
        worst = max(worst, r);
        lo = min(lo, l);
        hi = max(hi, l);
      }
      debugMessage("hilbert worst rejection dB, level range dB", (float)worst, (float)lo, (float)hi);
      CHECK(worst <= -60);
      CHECK(lo >= -0.001 && hi <= 0.001);
      double r, l;
      analytic(5, r, l);
      debugMessage("hilbert rejection at 5 Hz", (float)r);
      CHECK(r > -60);
    }
    {
      TEST("shifter sideband rejection");
      const double tones[] = {20, 50, 440, 1000, 5000, 15000};
      const float shifts[] = {7, 137.5f, 2000};
      double worst = -1e9, lo = 1e9, hi = -1e9;
      for(double p : tones){
        for(float s : shifts){
          for(int m = 0; m < 2; ++m){
            FreqShifter fs(SR);
            fs.setShift(s);
            fs.setMode(m ? FreqShifter::DOWN : FreqShifter::UP);
            double w, u;
            sidebands(fs, p, w, u);
            // both sidebands in the band: below it only the edge's rejection
            // is promised
            if(fabs(p - (m ? -s : s)) < 20 || fabs(p + (m ? -s : s)) < 20)
              continue;
            worst = max(worst, u - w);
            lo = min(lo, w);
            hi = max(hi, w);
          }
        }
      }
      debugMessage("shifter worst rejection dB, level range dB", (float)worst, (float)lo, (float)hi);
      CHECK(worst <= -60);
      CHECK(lo >= -0.001 && hi <= 0.001);
    }
    {
      TEST("oscillator");
      double err = 0, norm = 0;
      for(uint32_t i = 0; i < 100000; ++i){
        uint32_t ph = i * 42949u + (i * i) * 7u;
        float c, s;
        FreqShifter::quadrature(ph, c, s);
        double t = 2 * M_PI * (ph / 4294967296.0);
        err = max(err, max(fabs(c - cos(t)), fabs(s - sin(t))));
        norm = max(norm, fabs((double)c * c + (double)s * s - 1));
      }
      debugMessage("oscillator error, norm error (x1e9)", (float)(err * 1e9), (float)(norm * 1e9));
      CHECK(err < 2e-7);
      CHECK(norm < 4e-7);
      // exact quarter turns
      float c, s;
      FreqShifter::quadrature(0, c, s);
      CHECK_EQUAL(c, 1.0f);
      CHECK_EQUAL(s, 0.0f);
      FreqShifter::quadrature(1u << 30, c, s);
      CHECK_EQUAL(c, 0.0f);
      CHECK_EQUAL(s, 1.0f);
      FreqShifter::quadrature(2u << 30, c, s);
      CHECK_EQUAL(c, -1.0f);
      FreqShifter::quadrature(3u << 30, c, s);
      CHECK_EQUAL(s, -1.0f);
    }
    {
      TEST("shift accuracy");
      const float shifts[] = {0.5f, 7, 137.5f, 2000, -1234.5f};
      size_t len = 2 * (size_t)SR;
      float* y = new float[len];
      double worst = 0;
      for(float s : shifts){
        FreqShifter fs(SR);
        fs.setShift(s);
        double p = 1000;
        for(size_t n = 0; n < SR / 2; ++n)
          fs.process((float)cos(2 * M_PI * p * n / SR));
        for(size_t n = 0; n < len; ++n)
          y[n] = fs.process((float)cos(2 * M_PI * p * (n + SR / 2) / SR));
        double f = frequency(y, len, p + s);
        worst = max(worst, fabs(f - (p + s)));
      }
      delete[] y;
      debugMessage("shift error Hz", (float)worst);
      CHECK(worst < 1e-4);
      // the phase accumulator: 1000 turns in a second, within the
      // increment's float rounding (under 8 units of 2^-32 a sample)
      FreqShifter fs(SR);
      fs.setShift(1000);
      for(int n = 0; n < 48000; ++n)
        fs.process(0.0f);
      debugMessage("phase after 1000 turns", offTurn(fs.getPhase()));
      CHECK(offTurn(fs.getPhase()) < 48000 * 8 / 4294967296.0f);
    }
    {
      TEST("down, negative, both, reflection");
      FreqShifter a(SR), b(SR), c(SR);
      a.setShift(300);
      a.setMode(FreqShifter::DOWN);
      b.setShift(-300);
      b.setMode(FreqShifter::UP);
      c.setShift(300);
      c.setMode(FreqShifter::BOTH);
      FreqShifter d(SR);
      d.setShift(300);
      float maxd = 0, maxb = 0;
      for(int n = 0; n < 48000; ++n){
        float x = 0.5f * sinf(2 * (float)M_PI * 440 * n / SR) + 0.25f * sinf(2 * (float)M_PI * 3100 * n / SR);
        float u, dn;
        d.process(x, u, dn);
        maxd = max(maxd, fabsf(a.process(x) - b.process(x)));
        maxb = max(maxb, fabsf(c.process(x) - 0.5f * (u + dn)));
      }
      debugMessage("down vs negative, both vs mean (x1e9)", maxd * 1e9f, maxb * 1e9f);
      CHECK(maxd <= 1e-6f);
      CHECK(maxb <= 1e-7f);
      // 100 Hz up by -300: -200 Hz, heard at 200 Hz
      FreqShifter r(SR);
      r.setShift(-300);
      double w, u;
      sidebands(r, 100, w, u);
      CHECK(w > -0.001 && w < 0.001);
      CHECK(u - w < -60);
    }
    {
      TEST("shift per sample");
      const size_t len = 9600;
      float* in = new float[len];
      float* out = new float[len];
      float* ref = new float[len];
      float* shift = new float[len];
      for(size_t n = 0; n < len; ++n){
        in[n] = 0.7f * sinf(2 * (float)M_PI * 1000 * n / SR);
        shift[n] = 250;
      }
      FreqShifter a(SR), b(SR);
      a.setShift(250);
      a.process(in, ref, len);
      b.setShift(-40);
      b.processWithShift(in, out, shift, len);
      bool same = true;
      for(size_t n = 0; n < len; ++n)
        same = same && out[n] == ref[n];
      CHECK(same);
      CHECK_EQUAL(b.getShift(), -40.0f);
      // a sweep from -500 to 500 Hz, through zero, against I cos - Q sin
      for(size_t n = 0; n < len; ++n)
        shift[n] = -500 + 1000.0f * n / len;
      FreqShifter c(SR);
      c.processWithShift(in, out, shift, len);
      HilbertTransformer h;
      double phi = 0, err = 0;
      for(size_t n = 0; n < len; ++n){
        float re, im;
        h.process(in[n], re, im);
        double y = re * cos(phi) - im * sin(phi);
        err = max(err, fabs(y - out[n]));
        phi += 2 * M_PI * (double)(int32_t)(shift[n] * (4294967296.0f / SR)) / 4294967296.0;
      }
      debugMessage("sweep error (x1e9)", (float)(err * 1e9));
      CHECK(err < 1e-6);
      delete[] in;
      delete[] out;
      delete[] ref;
      delete[] shift;
    }
    {
      TEST("feedback");
      // shift 0: up is I, so the loop is I-chain(x + g y[n-1]) exactly
      FreqShifter fs(SR);
      fs.setFeedback(0.6f);
      HilbertTransformer h;
      float last = 0;
      bool same = true;
      for(int n = 0; n < 4800; ++n){
        float x = n == 0 ? 1.0f : 0.0f;
        float re, im;
        h.process(x + 0.6f * last, re, im);
        last = re;
        same = same && fs.process(x) == re;
      }
      CHECK(same);
      // bounded at the largest feedback, every mode, shifts up and down,
      // then dying away
      const float shifts[] = {0, 3, -50, 700};
      float peak = 0, tail = 0;
      for(int m = 0; m < 3; ++m){
        for(float s : shifts){
          FreqShifter f(SR);
          f.setFeedback(10);
          CHECK_EQUAL(f.getFeedback(), FreqShifter::MAX_FEEDBACK);
          f.setShift(s);
          f.setMode((FreqShifter::Mode)m);
          RandomSource rng(7 + m);
          for(int n = 0; n < 5 * SR; ++n)
            peak = max(peak, fabsf(f.process(0.5f * rng.nextBipolar())));
          for(int n = 0; n < 5 * SR; ++n){
            float y = f.process(0.0f);
            if(n > 4 * SR)
              tail = max(tail, fabsf(y));
          }
        }
      }
      debugMessage("feedback peak, tail", peak, tail);
      CHECK(peak < 20);
      CHECK(tail < 1e-6f);
      FreqShifter g(SR);
      g.setFeedback(-10);
      CHECK_EQUAL(g.getFeedback(), -FreqShifter::MAX_FEEDBACK);
    }
    {
      TEST("block length");
      // blocks of 32 and of 7 samples against one sample at a time, the
      // feedback off (the blocks' own path) and on in turn every 224 samples
      const size_t len = 224 * 21;
      float* in = new float[len];
      float* a = new float[len];
      float* b = new float[len];
      float* u = new float[len];
      float* d = new float[len];
      RandomSource rng(3);
      for(size_t n = 0; n < len; ++n)
        in[n] = rng.nextBipolar();
      FreqShifter x(SR), y(SR), z(SR);
      x.setShift(123.4f);
      y.setShift(123.4f);
      z.setShift(123.4f);
      for(size_t s = 0; s < len; s += 224){
        float g = (s / 224) % 3 == 0 ? 0.0f : 0.5f;
        x.setFeedback(g);
        y.setFeedback(g);
        z.setFeedback(g);
        for(size_t n = s; n < s + 224; ++n)
          a[n] = x.process(in[n]);
        for(size_t n = s; n < s + 224; n += 32)
          y.process(FloatArray(in + n, 32), FloatArray(b + n, 32));
        for(size_t n = s; n < s + 224; n += 7)
          z.process(in + n, u + n, d + n, 7);
      }
      bool same = true;
      for(size_t n = 0; n < len; ++n)
        same = same && a[n] == b[n] && a[n] == u[n];
      CHECK(same);
      // in place, with and without feedback
      FreqShifter w(SR);
      w.setShift(123.4f);
      memcpy(b, in, len * sizeof(float));
      for(size_t s = 0; s < len; s += 224){
        w.setFeedback((s / 224) % 3 == 0 ? 0.0f : 0.5f);
        w.process(b + s, b + s, 224);
      }
      same = true;
      for(size_t n = 0; n < len; ++n)
        same = same && a[n] == b[n];
      CHECK(same);
      HilbertTransformer h1, h2;
      h1.process(in, u, d, len);
      memcpy(b, in, len * sizeof(float));
      h2.process(FloatArray(b, len), FloatArray(b, len), FloatArray(a, len));
      same = true;
      for(size_t n = 0; n < len; ++n)
        same = same && u[n] == b[n] && d[n] == a[n];
      CHECK(same);
      delete[] in;
      delete[] a;
      delete[] b;
      delete[] u;
      delete[] d;
    }
    {
      TEST("state and settings");
      FreqShifter fs(SR);
      CHECK_EQUAL(fs.getSampleRate(), SR);
      CHECK_EQUAL(fs.getShift(), 0.0f);
      CHECK(fs.getMode() == FreqShifter::UP);
      fs.setShift(1e6f);
      CHECK_CLOSE(fs.getShift(), 0.4999f * SR, 0.01f);
      fs.setShift(-1e6f);
      CHECK_CLOSE(fs.getShift(), -0.4999f * SR, 0.01f);
      fs.setPhase(1.25f);
      CHECK_CLOSE(fs.getPhase(), 0.25f, 1e-7f);
      fs.setPhase(-0.25f);
      CHECK_CLOSE(fs.getPhase(), 0.75f, 1e-7f);
      fs.setPhase(-1e-9f);
      CHECK_EQUAL(fs.getPhase(), 0.0f);
      // shift 0 at a quarter turn: up is -Q
      fs.setShift(0);
      fs.setPhase(0.25f);
      HilbertTransformer h;
      bool ok = true;
      for(int n = 0; n < 1000; ++n){
        float x = sinf(n * 0.1f), re, im;
        h.process(x, re, im);
        ok = ok && fabsf(fs.process(x) + im) < 1e-7f;
      }
      CHECK(ok);
      // reset: a fresh shifter
      FreqShifter a(SR), b(SR);
      a.setShift(55);
      b.setShift(55);
      a.setFeedback(0.5f);
      b.setFeedback(0.5f);
      for(int n = 0; n < 1000; ++n)
        a.process(sinf(n * 0.3f));
      a.reset();
      ok = true;
      for(int n = 0; n < 1000; ++n)
        ok = ok && a.process(sinf(n * 0.01f)) == b.process(sinf(n * 0.01f));
      CHECK(ok);
      // the sample rate: the same shift in Hz
      FreqShifter c(SR);
      c.setShift(1000);
      c.setSampleRate(96000);
      CHECK_EQUAL(c.getShift(), 1000.0f);
      for(int n = 0; n < 96; ++n)
        c.process(0.0f);
      CHECK(offTurn(c.getPhase()) < 96 * 8 / 4294967296.0f);
      // huge input stays finite (feedback off: no loop to bound)
      FreqShifter* p = FreqShifter::create(SR);
      p->setShift(77);
      RandomSource rng(1);
      bool finite = true;
      for(int n = 0; n < 48000; ++n){
        float y = p->process((n & 1 ? 1e30f : 1e-30f) * rng.nextBipolar());
        finite = finite && y == y && fabsf(y) < 1e32f;
      }
      CHECK(finite);
      CHECK(&p->getHilbertTransformer() != NULL);
      FreqShifter::destroy(p);
      HilbertTransformer* q = HilbertTransformer::create();
      HilbertTransformer::destroy(q);
    }
  }
};
