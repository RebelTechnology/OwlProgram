#include "TestPatch.hpp"
#include "ModalBank.h"
#include "RandomLFO.h"

/*
 * Unit test for ModalBank (ModalBank.h).
 *
 * Each mode's frequency and T60, measured from the impulse response (zero
 * crossings; the energy drop between two windows), are within 1% of the set
 * values, and its amplitude is b g; so are T60s of 30, 100 and 300 s. Lossless modes hold their level within
 * 0.05 dB over ten minutes. A whole-table change and a smaller mode count
 * leave no step in the output. setPlate() gives the thin-plate f_mn,
 * sorted, with the T60 law, the count a brute-force enumeration gives, and
 * the bounds. Steady output does not depend on the block length, and
 * in-place processing matches.
 */
class ModalBankTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // Impulse of amplitude a into the bank, n samples of the left output, in
  // blocks of len
  static void impulse(ModalBank* bank, float* y, size_t n, size_t len = 32, float a = 1){
    float* in = new float[len];
    float* r = new float[len];
    for(size_t i = 0; i < n; i += len){
      size_t k = min(len, n - i);
      memset(in, 0, len * sizeof(float));
      if(i == 0)
        in[0] = a;
      bank->process(in, y + i, r, k);
    }
    delete[] in;
    delete[] r;
  }

  // Frequency from the zero crossings of y[from, to), linearly interpolated
  static double crossingFrequency(const float* y, size_t from, size_t to){
    double first = -1, last = -1;
    int crossings = 0;
    for(size_t i = from + 1; i < to; ++i){
      if((y[i - 1] < 0) != (y[i] < 0) && y[i] != y[i - 1]){
        double t = i - 1 + y[i - 1] / (double)(y[i - 1] - y[i]);
        if(first < 0)
          first = t;
        last = t;
        crossings++;
      }
    }
    return crossings > 1 ? 0.5 * (crossings - 1) * SR / (last - first) : 0;
  }

  static double windowEnergy(const float* y, size_t from, size_t w){
    double e = 0;
    for(size_t i = from; i < from + w; ++i)
      e += (double)y[i] * y[i];
    return e;
  }

  // T60 from the energy drop between windows of w samples at from and from + span
  static double energyT60(const float* y, size_t from, size_t span, size_t w){
    double drop = 10 * log10(windowEnergy(y, from, w) / windowEnergy(y, from + span, w));
    return 60.0 * span / SR / drop;
  }

  static double peak(const float* y, size_t from, size_t to){
    double p = 0;
    for(size_t i = from; i < to; ++i)
      p = max(p, (double)fabsf(y[i]));
    return p;
  }

  // The largest |second difference| within w of at, relative to the largest
  // elsewhere after the onset: a step or a kink at the change stands out
  static double stepRatio(const float* y, size_t n, size_t at, size_t w){
    double near = 0, far = 0;
    size_t farCount = 0;
    for(size_t i = 512; i < n; ++i){
      double d = fabs((double)y[i] - 2.0 * y[i - 1] + y[i - 2]);
      if(i + w > at && i < at + w)
        near = max(near, d);
      else{
        far = max(far, d);
        farCount++;
      }
    }
    return farCount ? near / far : 0;
  }

  ModalBankTestPatch(){
    {
      TEST("ModalBank: mode frequency, T60 and amplitude within 1%");
      const float f[] = {30, 110, 440, 1000, 3300, 7000, 12000, 19000};
      const float t60[] = {6, 3, 2, 1.5f, 0.8f, 0.5f, 0.3f, 0.25f};
      const size_t modes = sizeof(f) / sizeof(f[0]);
      ModalBank* bank = ModalBank::create(SR, modes);
      double worstF = 0, worstT = 0, worstA = 0;
      for(size_t k = 0; k < modes; ++k){
        for(size_t j = 0; j < modes; ++j)
          bank->setMode(j, f[j], t60[j], j == k ? 0.5f : 0, j == k ? 0.8f : 0, 0);
        bank->reset();
        // the span drops 36 dB; the windows hold many periods
        size_t span = (size_t)(0.6f * t60[k] * SR);
        size_t w = max((size_t)(8 * SR / f[k]), (size_t)1024);
        size_t n = span + w + 1;
        float* y = new float[n];
        impulse(bank, y, n);
        double fm = crossingFrequency(y, 0, span);
        double tm = energyT60(y, 0, span, w);
        // amplitude over the first period, less the decay: against b g
        size_t period = (size_t)(32 * SR / f[k]) + 2;
        double am = 0;
        for(size_t i = 0; i < period; ++i)
          am = max(am, fabs(y[i]) * pow(10.0, 3.0 * i / (t60[k] * SR)));
        worstF = max(worstF, fabs(fm / f[k] - 1));
        worstT = max(worstT, fabs(tm / t60[k] - 1));
        worstA = max(worstA, fabs(am / (0.5 * 0.8) - 1));
        if(fabs(fm / f[k] - 1) > 0.01 || fabs(tm / t60[k] - 1) > 0.01)
          debugMessage("mode, f, t60", (float)k, (float)fm, (float)tm);
        delete[] y;
      }
      CHECK(worstF < 0.01);
      CHECK(worstT < 0.01);
      CHECK(worstA < 0.01);
      debugMessage("worst f, t60, amplitude error", (float)worstF, (float)worstT, (float)worstA);
      ModalBank::destroy(bank);
    }
    {
      TEST("ModalBank: long T60s (30, 100, 300 s) within 1%");
      // r is within a few float steps of 1 here: a float r alone is up to
      // 12% off at 229 s. Energy over a second at 1 s and after 0.6 T60
      // (36 dB down): equal windows of an exponential decay, so the ratio
      // is the decay's.
      const float f[] = {130.8128f, 1000, 9000};
      const float t60[] = {30, 100, 300};
      const size_t len = 64, w = (size_t)SR;
      float x[len], y[len], r[len];
      double worst = 0;
      for(float tk : t60){
        for(float fk : f){
          ModalBank* bank = ModalBank::create(SR, 1);
          bank->setMode(0, fk, tk, 1, 1, 0);
          bank->reset();
          const size_t from = (size_t)SR, to = from + (size_t)(0.6f * tk * SR);
          double e0 = 0, e1 = 0;
          for(size_t pos = 0; pos < to + w; pos += len){
            memset(x, 0, sizeof(x));
            x[0] = pos == 0;
            bank->process(x, y, r, len);
            for(size_t i = 0; i < len; ++i){
              size_t t = pos + i;
              if(t >= from && t < from + w)
                e0 += (double)y[i] * y[i];
              else if(t >= to && t < to + w)
                e1 += (double)y[i] * y[i];
            }
          }
          double tm = 60.0 * (to - from) / SR / (10 * log10(e0 / e1));
          double err = fabs(tm / tk - 1);
          if(err > 0.01)
            debugMessage("long T60: f, set, measured", fk, tk, (float)tm);
          worst = max(worst, err);
          ModalBank::destroy(bank);
        }
      }
      CHECK(worst < 0.01);
      debugMessage("long T60 (30-300 s): worst error", (float)worst);
    }
    {
      TEST("ModalBank: lossless modes hold their level for 10 minutes");
      // single-precision rounding walks the level of a lossless mode a
      // little (most at high frequencies, where the orbit is a thin
      // ellipse); it must not grow
      const float f[] = {20, 250, 1234.5f, 5000, 9000, 15000, 21000};
      const size_t modes = sizeof(f) / sizeof(f[0]);
      const size_t len = 128;
      const size_t blocks = (size_t)(600 * SR) / len, sec = (size_t)SR / len;
      const double bound = pow(10.0, 0.05 / 20);
      float x[len], y[len], r[len];
      double worstDrift = 0, worstPeak = 0;
      for(size_t k = 0; k < modes; ++k){
        ModalBank* bank = ModalBank::create(SR, 1);
        bank->setMode(0, f[k], 0, 1, 1, 1);
        bank->reset();
        double first = 0, lastPeak = 0, whole = 0;
        for(size_t b = 0; b < blocks; ++b){
          memset(x, 0, sizeof(x));
          x[0] = b == 0;
          bank->process(x, y, r, len);
          double pk = peak(y, 0, len);
          if(b < sec)
            first = max(first, pk);
          if(b >= blocks - sec)
            lastPeak = max(lastPeak, pk);
          whole = max(whole, pk);
        }
        double drift = 20 * log10(lastPeak / first);
        CHECK(fabs(drift) < 0.05);
        CHECK(whole <= first * bound);
        CHECK(fabs(first - 1) < 0.01);
        worstDrift = max(worstDrift, fabs(drift));
        worstPeak = max(worstPeak, 20 * log10(whole / first));
        ModalBank::destroy(bank);
      }
      debugMessage("lossless, 10 min: worst drift, worst peak over the first second (dB)",
                   (float)worstDrift, (float)worstPeak);
    }
    {
      TEST("ModalBank: bounded under full-scale noise at every T60");
      const size_t modes = 64;
      ModalBank* bank = ModalBank::create(SR, modes);
      RandomSource rng(3);
      for(size_t k = 0; k < modes; ++k){
        float t = k % 4 == 0 ? 0 : 0.1f * (k + 1);
        float g = 1.0f / modes;
        bank->setMode(k, 40 + 300 * k, t, 1, g, -g);
      }
      bank->reset();
      const size_t len = 32;
      float x[len], l[len], r[len];
      bool finite = true;
      double top = 0;
      for(int b = 0; b < (int)(20 * SR / len); ++b){
        for(size_t i = 0; i < len; ++i)
          x[i] = b < (int)(SR / len) ? rng.nextBipolar() : 0;
        bank->process(x, l, r, len);
        for(size_t i = 0; i < len; ++i){
          finite = finite && l[i] == l[i] && r[i] == r[i];
          top = max(top, (double)max(fabsf(l[i]), fabsf(r[i])));
        }
      }
      CHECK(finite);
      // a resonator's state is bounded by its input's sum over the decay;
      // here a lossless mode's amplitude random-walks: sqrt(N) for N inputs
      CHECK(top < sqrt(SR) * 4);
      ModalBank::destroy(bank);
    }
    {
      TEST("ModalBank: a whole-table change leaves no step");
      const size_t modes = 16, len = 32;
      ModalBank* bank = ModalBank::create(SR, modes);
      ModalMode a[modes], b[modes];
      for(size_t k = 0; k < modes; ++k){
        a[k] = {60.0f + 97 * k, 0, 1, 1.0f / modes, 0.5f / modes};
        b[k] = {85.0f + 131 * k, 0, 0.3f, -0.7f / modes, 1.0f / modes};
      }
      bank->setModes(a, modes);
      bank->reset();
      const size_t n = 8192, at = 4096;
      float* y = new float[n];
      float* yr = new float[n];
      float in[len], r[len];
      for(size_t i = 0; i < n; i += len){
        memset(in, 0, sizeof(in));
        if(i == 0)
          in[0] = 1;
        if(i == at)
          bank->setModes(b, modes);
        bank->process(in, y + i, r, len);
        memcpy(yr + i, r, sizeof(r));
      }
      double ratio = stepRatio(y, n, at, len);
      double ratioR = stepRatio(yr, n, at, len);
      CHECK(ratio < 1.5);
      CHECK(ratioR < 1.5);
      // the measure sees a step of a tenth of the output's peak
      float* z = new float[n];
      memcpy(z, y, n * sizeof(float));
      double p = peak(y, 0, n);
      for(size_t i = at; i < n; ++i)
        z[i] += 0.1f * (float)p;
      CHECK(stepRatio(z, n, at, len) > 3);
      debugMessage("table change: step ratio left, right", (float)ratio, (float)ratioR);
      delete[] y;
      delete[] yr;
      delete[] z;
      ModalBank::destroy(bank);
    }
    {
      TEST("ModalBank: a smaller mode count fades the dropped modes out");
      const size_t modes = 8, len = 32;
      ModalBank* bank = ModalBank::create(SR, modes);
      for(size_t k = 0; k < modes; ++k)
        bank->setMode(k, 200.0f + 150 * k, 0, 1, 0.1f, 0.1f);
      CHECK_EQUAL(bank->getModeCount(), modes);
      bank->reset();
      const size_t n = 4096, at = 2048;
      float* y = new float[n];
      float in[len], r[len];
      for(size_t i = 0; i < n; i += len){
        memset(in, 0, sizeof(in));
        if(i == 0)
          in[0] = 1;
        if(i == at)
          bank->setModeCount(3);
        bank->process(in, y + i, r, len);
      }
      CHECK(stepRatio(y, n, at, len) < 1.5);
      CHECK_EQUAL(bank->getModeCount(), (size_t)3);
      // the remaining output is the three modes alone
      ModalBank* ref = ModalBank::create(SR, 3);
      for(size_t k = 0; k < 3; ++k)
        ref->setMode(k, 200.0f + 150 * k, 0, 1, 0.1f, 0.1f);
      ref->reset();
      float* z = new float[n];
      impulse(ref, z, n, len);
      double diff = 0;
      for(size_t i = at + len; i < n; ++i)
        diff = max(diff, (double)fabsf(y[i] - z[i]));
      CHECK(diff < 1e-5);
      // raising the count again brings the modes back silent, then ramped
      bank->setModeCount(modes);
      memset(in, 0, sizeof(in));
      bank->process(in, y, r, len);
      float y1 = y[len - 1];
      ref->process(in, z, r, len);
      CHECK(fabsf(y1 - z[len - 1]) < 1e-5);
      delete[] y;
      delete[] z;
      ModalBank::destroy(bank);
      ModalBank::destroy(ref);
    }
    {
      TEST("ModalBank: steady output does not depend on the block length; in place");
      const size_t modes = 9, n = 3000;
      float* ref = new float[n];
      float* y = new float[n];
      const size_t lens[] = {32, 1, 7, 128, 500};
      for(size_t li = 0; li < sizeof(lens) / sizeof(lens[0]); ++li){
        ModalBank* bank = ModalBank::create(SR, modes);
        for(size_t k = 0; k < modes; ++k)
          bank->setMode(k, 100.0f + 777 * k, 0.5f + k, 1, 0.2f, 0.1f);
        bank->reset();
        impulse(bank, li == 0 ? ref : y, n, lens[li]);
        if(li > 0){
          double diff = 0;
          for(size_t i = 0; i < n; ++i)
            diff = max(diff, (double)fabsf(y[i] - ref[i]));
          CHECK(diff == 0);
        }
        ModalBank::destroy(bank);
      }
      // in place: the input buffer is the left output
      ModalBank* bank = ModalBank::create(SR, modes);
      for(size_t k = 0; k < modes; ++k)
        bank->setMode(k, 100.0f + 777 * k, 0.5f + k, 1, 0.2f, 0.1f);
      bank->reset();
      float buf[64], r[64];
      double diff = 0;
      for(size_t i = 0; i + 64 <= n; i += 64){
        memset(buf, 0, sizeof(buf));
        if(i == 0)
          buf[0] = 1;
        bank->process(buf, buf, r, 64);
        for(size_t j = 0; j < 64; ++j)
          diff = max(diff, (double)fabsf(buf[j] - ref[i + j]));
      }
      CHECK(diff == 0);
      delete[] ref;
      delete[] y;
      ModalBank::destroy(bank);
    }
    {
      TEST("ModalBank: setPlate gives the thin-plate modes");
      PlateModel p;
      const size_t modes = 200;
      ModalBank* bank = ModalBank::create(SR, modes);
      size_t got = bank->setPlate(p);
      CHECK_EQUAL(got, modes);
      CHECK_EQUAL(bank->getModeCount(), modes);
      double h = p.thickness;
      double d = p.youngs * h * h * h / (12 * (1 - (double)p.poisson * p.poisson));
      double a = 0.5 * M_PI * sqrt(d / (p.density * h));
      CHECK_CLOSE(bank->getPlateCoefficient(p), a, a * 1e-5);
      // brute force: the 200 lowest q = (m / lx)^2 + (n / ly)^2
      const int big = 200;
      double* all = new double[big * big];
      int na = 0;
      for(int m = 1; m <= big; ++m)
        for(int n = 1; n <= big; ++n)
          all[na++] = a * ((m / (double)p.width) * (m / (double)p.width)
                           + (n / (double)p.height) * (n / (double)p.height));
      std::sort(all, all + na);
      double worst = 0;
      bool sorted = true;
      for(size_t k = 0; k < modes; ++k){
        worst = max(worst, fabs(bank->getFrequency(k) / all[k] - 1));
        if(k)
          sorted = sorted && bank->getFrequency(k) >= bank->getFrequency(k - 1);
      }
      CHECK(worst < 1e-5);
      CHECK(sorted);
      // the 200th mode is below the 201st: a whole set of the lowest
      CHECK(bank->getFrequency(modes - 1) <= all[modes]);
      // T60 law: t60Low at DC, t60High at highFrequency
      CHECK_CLOSE(ModalBank::getPlateT60(p, 0), p.t60Low, 1e-4);
      CHECK_CLOSE(ModalBank::getPlateT60(p, p.highFrequency), p.t60High, 1e-4);
      double t = bank->getT60(modes - 1), fk = bank->getFrequency(modes - 1);
      double s0 = 6.907755 / p.t60Low;
      double s2 = (6.907755 / p.t60High - s0) / (p.highFrequency * p.highFrequency);
      CHECK_CLOSE(t, 6.907755 / (s0 + s2 * fk * fk), 1e-4 * t);
      // a thicker plate: fewer modes in [200, 1000] Hz than the bank holds
      p.thickness = 0.004f;
      p.minFrequency = 200;
      p.maxFrequency = 1000;
      // f_mn scales with the thickness
      int inBand = 0;
      for(int i = 0; i < na; ++i){
        double fi = all[i] * 8;
        inBand += fi >= 200 && fi <= 1000;
      }
      got = bank->setPlate(p);
      CHECK((int)got == inBand);
      if((int)got != inBand)
        debugMessage("plate: found, brute force", (float)got, (float)inBand);
      CHECK(got < modes);
      CHECK(bank->getFrequency(0) >= 200);
      CHECK(bank->getFrequency(got - 1) <= 1000);
      debugMessage("plate: modes in 200-1000 Hz at 4 mm", (float)got);
      // and it renders: bounded, not silent
      float* y = new float[4800];
      impulse(bank, y, 4800);
      double pk = peak(y, 0, 4800);
      CHECK(pk > 1e-4 && pk < 10);
      delete[] y;
      delete[] all;
      ModalBank::destroy(bank);
    }
  }
};
