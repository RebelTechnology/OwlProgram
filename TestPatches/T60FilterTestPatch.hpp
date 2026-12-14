#include "TestPatch.hpp"
#include "T60Filter.h"

/*
 * Unit test for T60Filter.h. For random delays of 0.01-0.3 s and random
 * octave T60 profiles (0.2-20 s, each octave 22% shorter to 10% longer than
 * the one below), the designed attenuation must give these T60 errors:
 *
 *   OnePoleT60Filter, ShelfT60Filter  DC and Nyquist within 0.1%; the shelf's
 *                                     lowest and highest bands within 8%
 *   TwoStageT60Filter                 every band within 0.2% where no band needs
 *                                     more than 30 dB per pass (T60 >= 2 delays);
 *                                     over all profiles, 99% of bands within 1%,
 *                                     all within 10%
 *
 * with |H| < 1 everywhere. Rendered impulse responses must give the designed
 * T60s within 0.005%, and output must
 * stay continuous while the coefficients ramp to a new design.
 */
class T60FilterTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr size_t BANDS = T60Filter::BANDS;
  static constexpr int TRIALS = 1000;

  struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed): s(seed) {}
    double uniform(double lo, double hi){
      s ^= s << 13;
      s ^= s >> 17;
      s ^= s << 5;
      return lo + (hi - lo) * (s >> 8) / 16777216.0;
    }
  };

  static void randomProfile(Rng& rng, float& delay, float* t60){
    delay = (float)(rng.uniform(0.01, 0.3) * SR);
    double t = exp(rng.uniform(log(0.5), log(8.0)));
    for(size_t k = 0; k < BANDS; ++k){
      if(k > 0)
        t *= exp(rng.uniform(-0.25, 0.1));
      t60[k] = (float)min(max(t, 0.2), 20.0);
    }
  }

  // |H| of first-order {b0, b1, a1} (a1 negated) and biquad {b0, b1, b2, -a1, -a2} in double
  static double mag1(const float* c, double hz){
    double w = 2 * M_PI * hz / SR;
    double nr = c[0] + c[1] * cos(w), ni = -c[1] * sin(w);
    double dr = 1 - c[2] * cos(w), di = c[2] * sin(w);
    return sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
  }
  // the designed two-stage response: the shelf, and the sections' analog
  // prototypes at their fitted gains through the prewarped bilinear transform
  static double magTwoStage(const TwoStageT60Filter* f, double hz){
    double m = mag1(f->getShelfCoefficients(), hz);
    const double q = TwoStageT60Filter::Q;
    for(size_t k = 0; k < BANDS; ++k){
      double g = f->getBandGains()[k];
      double v = pow(10, fabs(g) / 20);
      double o = tan(M_PI * hz / SR) / tan(M_PI * T60Filter::getBandFrequency(k) / SR);
      double x = (1 - o * o) * (1 - o * o);
      double h = sqrt((x + v * v * o * o / (q * q)) / (x + o * o / (q * q)));
      m *= g >= 0 ? h : 1 / h;
    }
    return m;
  }
  // T60 error in percent of the target, for an achieved magnitude
  static double t60Error(double magnitude, float t60, float delay){
    double achieved = -60.0 * delay / (SR * 20 * log10(magnitude));
    return fabs(t60 - achieved) / t60 * 100;
  }
  // |DFT| of x at hz (Goertzel)
  static double dft(const float* x, size_t n, double hz){
    double w = 2 * M_PI * hz / SR, re = 0, im = 0;
    for(size_t i = 0; i < n; ++i){
      re += x[i] * cos(w * i);
      im -= x[i] * sin(w * i);
    }
    return sqrt(re * re + im * im);
  }
  // largest |y[n] - y[n-1]| of a unit sine at hz through f over len samples
  // after `settle` samples; change(f, t) runs before each block from then
  // on, t samples after settle
  template<class F, class G>
  static float maxStep(F* f, float hz, size_t settle, size_t len, G change){
    const size_t block = 32;
    float in[block], out[block];
    float last = 0, step = 0;
    size_t n = 0;
    while(n < settle + len){
      if(n >= settle)
        change(f, n - settle);
      for(size_t i = 0; i < block; ++i)
        in[i] = sinf(2 * float(M_PI) * hz * (float)((n + i) % 48000) / SR);
      f->process(in, out, block);
      for(size_t i = 0; i < block; ++i){
        if(n + i >= settle)
          step = max(step, fabsf(out[i] - last));
        last = out[i];
      }
      n += block;
    }
    return step;
  }

  T60FilterTestPatch(){
    {
      TEST("gainDb and t60 invert each other; freeze and limits");
      CHECK_CLOSE(T60Filter::gainDb(2.0f, 4800, SR), -3.0f, 1e-5f);
      CHECK_CLOSE(T60Filter::t60(-3.0f, 4800, SR), 2.0f, 1e-5f);
      CHECK_EQUAL(T60Filter::gainDb(INFINITY, 4800, SR), 0.0f);
      CHECK_EQUAL(T60Filter::gainDb(0.0f, 4800, SR), T60Filter::MIN_GAIN_DB);
      CHECK_EQUAL(T60Filter::gainDb(1e-6f, 4800, SR), T60Filter::MIN_GAIN_DB);
      CHECK_EQUAL(T60Filter::getBandFrequency(0), 31.25f);
      CHECK_EQUAL(T60Filter::getBandFrequency(9), 16000.0f);
    }
    {
      TEST("one-pole and shelf exact at DC and Nyquist, shelf bands");
      Rng rng(1);
      float delay, t60[BANDS];
      randomProfile(rng, delay, t60);
      OnePoleT60Filter* op = OnePoleT60Filter::create(SR, delay, t60[0], t60[9]);
      ShelfT60Filter* sh = ShelfT60Filter::create(SR, delay, t60[0], t60[9]);
      double edge = 0, shelfBands = 0, mid = 0;
      float maxMag = 0;
      for(int t = 0; t < TRIALS; ++t){
        randomProfile(rng, delay, t60);
        op->setDelay(delay);
        op->setT60(t60);
        sh->setDelay(delay);
        sh->setT60(t60);
        edge = max(edge, t60Error(mag1(op->getCoefficients(), 0), t60[0], delay));
        edge = max(edge, t60Error(mag1(op->getCoefficients(), SR / 2), t60[9], delay));
        edge = max(edge, t60Error(mag1(sh->getCoefficients(), 0), t60[0], delay));
        edge = max(edge, t60Error(mag1(sh->getCoefficients(), SR / 2), t60[9], delay));
        shelfBands = max(shelfBands, t60Error(mag1(sh->getCoefficients(), 31.25), t60[0], delay));
        shelfBands = max(shelfBands, t60Error(mag1(sh->getCoefficients(), 16000), t60[9], delay));
        double gl = T60Filter::gainDb(t60[0], delay, SR), gh = T60Filter::gainDb(t60[9], delay, SR);
        mid = max(mid, fabs(20 * log10(mag1(sh->getCoefficients(), 1000)) - 0.5 * (gl + gh)));
        for(float hz = 10; hz < SR / 2; hz *= 1.02f){
          maxMag = max(maxMag, max(op->getMagnitude(hz), sh->getMagnitude(hz)));
        }
      }
      debugMessage("edge %, shelf band %, crossover dB", (float)edge, (float)shelfBands, (float)mid);
      CHECK(edge < 0.1);
      CHECK(shelfBands < 8);
      CHECK(mid < 0.01);
      CHECK(maxMag < 1.0f);
      // the single-precision magnitude agrees with the double one
      CHECK_CLOSE(sh->getMagnitude(250), (float)mag1(sh->getCoefficients(), 250), 1e-5f);
      OnePoleT60Filter::destroy(op);
      ShelfT60Filter::destroy(sh);
    }
    {
      TEST("two-stage per-band T60 error");
      Rng rng(2);
      float delay, t60[BANDS];
      randomProfile(rng, delay, t60);
      TwoStageT60Filter* f = TwoStageT60Filter::create(SR, delay, t60);
      double worst = 0, worst30 = 0, peak = 0;
      int within = 0;
      for(int t = 0; t < TRIALS; ++t){
        randomProfile(rng, delay, t60);
        f->setT60(t60, delay);
        bool moderate = true;
        for(size_t k = 0; k < BANDS; ++k)
          moderate = moderate && T60Filter::gainDb(t60[k], delay, SR) >= -30;
        for(size_t k = 0; k < BANDS; ++k){
          double e = t60Error(magTwoStage(f, T60Filter::getBandFrequency(k)), t60[k], delay);
          worst = max(worst, e);
          if(moderate)
            worst30 = max(worst30, e);
          within += e <= 1;
        }
        if(t % 4 == 0)
          for(double hz = 1; hz < SR / 2; hz *= 1.0136) // 512 log points
            peak = max(peak, magTwoStage(f, hz));
      }
      double fraction = within / (double)(TRIALS * BANDS);
      debugMessage("worst % (<= 30 dB), worst %, within 1%", (float)worst30, (float)worst, (float)fraction);
      debugMessage("max |H|", (float)peak);
      CHECK(worst30 < 0.2);
      CHECK(worst < 10);
      CHECK(fraction >= 0.99);
      CHECK(peak < 1 - 1e-6);
      // the single-precision magnitude agrees with the double one
      CHECK_CLOSE(f->getMagnitude(500), (float)magTwoStage(f, 500), 1e-4f);
      TwoStageT60Filter::destroy(f);
    }
    {
      TEST("two-stage freeze: infinite T60 is unity gain");
      float t60[BANDS];
      for(size_t k = 0; k < BANDS; ++k)
        t60[k] = INFINITY;
      TwoStageT60Filter* f = TwoStageT60Filter::create(SR, 4800, t60);
      double dev = 0;
      for(double hz = 10; hz < SR / 2; hz *= 1.05)
        dev = max(dev, fabs(magTwoStage(f, hz) - 1));
      debugMessage("freeze deviation", (float)dev);
      CHECK(dev < 1e-5);
      TwoStageT60Filter::destroy(f);
    }
    {
      TEST("rendered impulse responses match the designs");
      // the realised filters, rounding and all, against the designs in double
      const size_t n = 1 << 15;
      float* x = new float[n];
      float* y = new float[n];
      Rng rng(4);
      double worst[3] = {0, 0, 0};
      for(int t = 0; t < 12; ++t){
        float delay, t60[BANDS];
        randomProfile(rng, delay, t60);
        OnePoleT60Filter* op = OnePoleT60Filter::create(SR, delay, t60[0], t60[9]);
        ShelfT60Filter* sh = ShelfT60Filter::create(SR, delay, t60[0], t60[9]);
        TwoStageT60Filter* ts = TwoStageT60Filter::create(SR, delay, t60);
        T60Filter* filters[] = {op, sh, ts};
        for(int d = 0; d < 3; ++d){
          memset(x, 0, n * sizeof(float));
          x[0] = 1;
          for(size_t i = 0; i < n; i += 32) // in blocks, as on the device
            filters[d]->process(x + i, y + i, 32);
          for(size_t k = 0; k < BANDS; ++k){
            double hz = T60Filter::getBandFrequency(k);
            double design = d == 0 ? mag1(op->getCoefficients(), hz)
              : d == 1 ? mag1(sh->getCoefficients(), hz) : magTwoStage(ts, hz);
            // the T60 change the rendering makes, in percent
            double rendered = 20 * log10(dft(y, n, hz)), designed = 20 * log10(design);
            worst[d] = max(worst[d], fabs(rendered / designed - 1) * 100);
          }
        }
        OnePoleT60Filter::destroy(op);
        ShelfT60Filter::destroy(sh);
        TwoStageT60Filter::destroy(ts);
      }
      debugMessage("rendered vs designed T60 %", (float)worst[0], (float)worst[1], (float)worst[2]);
      CHECK(worst[0] < 0.005);
      CHECK(worst[1] < 0.005);
      CHECK(worst[2] < 0.005);
      delete[] x;
      delete[] y;
    }
    {
      TEST("block size does not change the output, ramping or not");
      float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
      float t60b[BANDS] = {1.0f, 1.0f, 0.9f, 0.8f, 0.8f, 0.7f, 0.6f, 0.5f, 0.4f, 0.3f};
      TwoStageT60Filter* a = TwoStageT60Filter::create(SR, 3000, t60);
      TwoStageT60Filter* b = TwoStageT60Filter::create(SR, 3000, t60);
      a->setRampLength(1000);
      b->setRampLength(1000);
      const size_t n = 4096;
      float* x = new float[n];
      float* ya = new float[n];
      float* yb = new float[n];
      Rng rng(3);
      for(size_t i = 0; i < n; ++i)
        x[i] = (float)rng.uniform(-1, 1);
      a->setT60(t60b);
      b->setT60(t60b);
      a->process(x, ya, n);
      for(size_t i = 0; i < n; i += 7)
        b->process(x + i, yb + i, min((size_t)7, n - i));
      float diff = 0;
      for(size_t i = 0; i < n; ++i)
        diff = max(diff, fabsf(ya[i] - yb[i]));
      CHECK(diff < 1e-6f);
      CHECK(!a->isRamping());
      // in place
      b->reset();
      a->reset();
      memcpy(yb, x, n * sizeof(float));
      a->process(x, ya, n);
      b->process(yb, yb, n);
      diff = 0;
      for(size_t i = 0; i < n; ++i)
        diff = max(diff, fabsf(ya[i] - yb[i]));
      CHECK(diff < 1e-6f);
      delete[] x;
      delete[] ya;
      delete[] yb;
      TwoStageT60Filter::destroy(a);
      TwoStageT60Filter::destroy(b);
    }
    {
      TEST("coefficient changes are continuous");
      // a unit sine at hz through |H| <= 1 moves by at most 2 sin(pi hz / SR)
      // per sample; the designs change 9632 samples in, at a phase of 240 degrees
      const float hz = 1000;
      const float bound = 2 * sinf(float(M_PI) * hz / SR) * 1.05f;
      const float delay = 4800;
      float slow[BANDS], fast[BANDS];
      for(size_t k = 0; k < BANDS; ++k){
        slow[k] = 10.0f - 0.5f * k;
        fast[k] = 0.4f - 0.02f * k;
      }
      auto onePole = [&](OnePoleT60Filter* f, size_t t){ if(t == 0) f->setT60(fast); };
      auto shelf = [&](ShelfT60Filter* f, size_t t){ if(t == 0){ f->setT60(fast); f->setCrossover(3000); } };
      auto twoStage = [&](TwoStageT60Filter* f, size_t t){ if(t == 0) f->setT60(fast); };
      for(size_t ramp : {(size_t)1024, (size_t)0}){
        OnePoleT60Filter* op = OnePoleT60Filter::create(SR, delay, slow[0], slow[9]);
        ShelfT60Filter* sh = ShelfT60Filter::create(SR, delay, slow[0], slow[9]);
        TwoStageT60Filter* ts = TwoStageT60Filter::create(SR, delay, slow);
        op->setRampLength(ramp);
        sh->setRampLength(ramp);
        ts->setRampLength(ramp);
        float a = maxStep(op, hz, 9632, 4800, onePole);
        float b = maxStep(sh, hz, 9632, 4800, shelf);
        float c = maxStep(ts, hz, 9632, 4800, twoStage);
        debugMessage("max step", a / bound, b / bound, c / bound);
        if(ramp){
          CHECK(a < bound);
          CHECK(b < bound);
          CHECK(c < bound);
        }else{
          // the test can tell: jumping to the new design steps the output
          CHECK(a > 2 * bound);
          CHECK(b > 2 * bound);
          CHECK(c > 2 * bound);
        }
        OnePoleT60Filter::destroy(op);
        ShelfT60Filter::destroy(sh);
        TwoStageT60Filter::destroy(ts);
      }
      // a new design mid-ramp starts from where the coefficients are
      TwoStageT60Filter* ts = TwoStageT60Filter::create(SR, delay, slow);
      float c = maxStep(ts, hz, 9632, 4800, [&](TwoStageT60Filter* f, size_t t){
        if(t == 0)
          f->setT60(fast);
        else if(t == 512){
          CHECK(f->isRamping());
          f->setT60(slow, 2000);
        }
      });
      CHECK(c < bound);
      TwoStageT60Filter::destroy(ts);
    }
  }
};

