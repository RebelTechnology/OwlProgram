#include "TestPatch.hpp"
#include "T60Filter.h"
#include "FDN.h"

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
 *   ThreeBandT60Filter                DC and Nyquist within 0.1%; the mid within
 *                                     0.01% wherever the two shelves can reach it,
 *                                     for crossovers 2-6 octaves apart
 *
 * with |H| < 1 everywhere (the three-band's no higher than its loudest
 * target). With frozen octaves among finite ones the two-stage's |H| may
 * not exceed 1 + 3e-6 at any frequency (a dense grid, off the band centres
 * too), and FDN<8> and ModulatedFDN<8> (whose made-up read loss takes
 * octaves to 0 dB per pass) with such T60s must decay over 10 minutes.
 * Rendered impulse responses must give the designed T60s within 0.005%,
 * output must stay continuous while the coefficients ramp to a new design,
 * and FDN must take the three-band filter as its attenuation. A two-stage
 * design taken in slices (beginT60(), designStep()) must render to the bit
 * as the one-shot design made when it ends, the filter keeping its design
 * until then.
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
        CHECK_EQUAL(sh->getT60Low(), t60[0]);
        CHECK_EQUAL(sh->getT60High(), t60[9]);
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
      TEST("three-band exact at DC and Nyquist, the mid wherever the shelves reach it");
      // The closed-form response in double, both shelves. The mid target is
      // reachable when it lies between the cascade's mid responses at the
      // two ends of the inner gain's range (the lowest and highest target),
      // the response being monotonic in the inner gain.
      Rng rng(5);
      float delay, t60[BANDS];
      randomProfile(rng, delay, t60);
      ThreeBandT60Filter* f = ThreeBandT60Filter::create(SR, delay, t60);
      const double crossovers[][2] = {{250, 4000}, {125, 8000}, {500, 2000}};
      for(auto& x : crossovers){
        f->setCrossovers((float)x[0], (float)x[1]);
        const double fm = f->getMidFrequency();
        double edge = 0, midReach = 0, worstMid = 0, over = 0;
        int reachable = 0, within = 0;
        for(int t = 0; t < TRIALS; ++t){
          randomProfile(rng, delay, t60);
          f->setDelay(delay);
          f->setT60(t60);
          const float* c = f->getCoefficients();
          auto mag = [&](double hz){ return mag1(c, hz) * mag1(c + 3, hz); };
          edge = max(edge, t60Error(mag(0), t60[0], delay));
          edge = max(edge, t60Error(mag(SR / 2), t60[9], delay));
          float tm = f->getT60Mid();
          double e = t60Error(mag(fm), tm, delay);
          double dl = T60Filter::gainDb(t60[0], delay, SR), dh = T60Filter::gainDb(t60[9], delay, SR);
          double dm = T60Filter::gainDb(tm, delay, SR);
          double lo = min(dl, min(dm, dh)), hi = max(dl, max(dm, dh));
          float ends[2];
          for(int j = 0; j < 2; ++j){
            float cc[6];
            double gm = pow(10, (j ? hi : lo) / 20);
            ShelfT60Filter::designShelf(cc, (float)pow(10, dl / 20), (float)gm, (float)x[0], SR);
            ShelfT60Filter::designShelf(cc + 3, 1.0f, (float)(pow(10, dh / 20) / gm), (float)x[1], SR);
            ends[j] = (float)(20 * log10(mag1(cc, fm) * mag1(cc + 3, fm)));
          }
          // a margin of 0.01 dB for the float rounding at the range's ends
          if(dm > min(ends[0], ends[1]) + 0.01 && dm < max(ends[0], ends[1]) - 0.01){
            ++reachable;
            midReach = max(midReach, e);
          }
          worstMid = max(worstMid, e);
          within += e <= 0.1;
          // never above the loudest target
          for(double hz = 1; hz < SR / 2; hz *= 1.05)
            over = max(over, 20 * log10(mag(hz)) - hi);
        }
        debugMessage("crossovers, edge %", (float)x[0], (float)x[1], (float)edge);
        debugMessage("mid %: reachable worst, all worst, within 0.1%", (float)midReach,
                     (float)worstMid, within / (float)TRIALS);
        debugMessage("reachable fraction, dB over the loudest target", reachable / (float)TRIALS, (float)over);
        CHECK(edge < 0.1);
        CHECK(midReach < 0.01);
        CHECK(over < 1e-4);
        CHECK(reachable > 0);
      }
      // the single-precision magnitude agrees with the double one
      const float* c = f->getCoefficients();
      CHECK_CLOSE(f->getMagnitude(700), (float)(mag1(c, 700) * mag1(c + 3, 700)), 1e-5f);
      ThreeBandT60Filter::destroy(f);
    }
    {
      TEST("three-band mid T60 from the octave bands; freeze; first design without a ramp");
      float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
      // at a band centre, that band; between two, the mean of their losses per pass
      CHECK_CLOSE(ThreeBandT60Filter::interpolateT60(t60, 1000), 1.8f, 1e-5f);
      CHECK_CLOSE(ThreeBandT60Filter::interpolateT60(t60, 1000 * sqrtf(2)),
                  2.0f / (1.0f / 1.8f + 1.0f / 1.4f), 1e-5f);
      CHECK_CLOSE(ThreeBandT60Filter::interpolateT60(t60, 10), 3.0f, 1e-6f);
      CHECK_CLOSE(ThreeBandT60Filter::interpolateT60(t60, 20000), 0.5f, 1e-6f);
      float frozen[BANDS];
      for(size_t k = 0; k < BANDS; ++k)
        frozen[k] = INFINITY;
      CHECK(isinf(ThreeBandT60Filter::interpolateT60(frozen, 700)));
      frozen[5] = 2.0f;
      // half the loss of a 2 s band: 4 s
      CHECK_CLOSE(ThreeBandT60Filter::interpolateT60(frozen, 1000 * sqrtf(2)), 4.0f, 1e-4f);
      ThreeBandT60Filter* f = ThreeBandT60Filter::create(SR, 3000, t60);
      CHECK_EQUAL(f->getMidFrequency(), 1000.0f);
      CHECK_CLOSE(f->getT60Mid(), 1.8f, 1e-5f);
      CHECK(!f->isRamping());
      f->setT60(frozen);
      CHECK(!f->isRamping());
      float x = 1, y;
      f->process(&x, &y, 1);
      f->setT60(t60);
      CHECK(f->isRamping());
      for(size_t k = 0; k < BANDS; ++k)
        frozen[k] = INFINITY;
      ThreeBandT60Filter* g = ThreeBandT60Filter::create(SR, 3000, frozen);
      double dev = 0;
      for(double hz = 10; hz < SR / 2; hz *= 1.05)
        dev = max(dev, fabs((double)g->getMagnitude(hz) - 1));
      CHECK(dev < 1e-6);
      debugMessage("three-band freeze deviation, bytes", (float)dev, (float)sizeof(ThreeBandT60Filter));
      ThreeBandT60Filter::destroy(f);
      ThreeBandT60Filter::destroy(g);
    }
    {
      TEST("FDN with three-band attenuation");
      float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
      FDN<4, ThreeBandT60Filter>* fdn = FDN<4, ThreeBandT60Filter>::create(SR, t60);
      for(size_t i = 0; i < 4; ++i){
        ThreeBandT60Filter* f = fdn->getFilter(i);
        // designed for the bands at once, before any audio
        CHECK(!f->isRamping());
        CHECK_CLOSE(f->getT60Mid(), 1.8f, 1e-5f);
        CHECK_CLOSE(f->getMagnitude(0), exp10f(T60Filter::gainDb(3.0f, f->getDelay(), SR) / 20), 1e-5f);
      }
      const size_t n = 4096;
      float* in = new float[n]();
      float* l = new float[n];
      float* r = new float[n];
      in[0] = 1;
      fdn->process(in, l, r, n);
      float peak = 0;
      for(size_t i = 0; i < n; ++i)
        peak = max(peak, max(fabsf(l[i]), fabsf(r[i])));
      CHECK(peak > 0 && peak < 10);
      delete[] in;
      delete[] l;
      delete[] r;
      FDN<4, ThreeBandT60Filter>::destroy(fdn);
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
      TEST("two-stage: no gain above 0 dB between band centres, near-infinite bands");
      // five octaves frozen and five at 2 s, both ways round, at FDN<8>'s
      // delays: unlimited, the sections overshoot to +0.11 dB near 400 Hz
      // and 1.2 kHz, and the loop grows
      double peak = 0, infLoss = 0, finite = 0;
      for(int way = 0; way < 2; ++way){
        float t60[BANDS];
        for(size_t k = 0; k < BANDS; ++k)
          t60[k] = (k < BANDS / 2) == (way == 0) ? INFINITY : 2.0f;
        for(size_t i = 0; i < 8; ++i){
          const float delay = (float)FDN<8>::getDefaultDelays()[i];
          TwoStageT60Filter* f = TwoStageT60Filter::create(SR, delay, t60);
          for(double hz = 1; hz < SR / 2; hz *= 1.002)
            peak = max(peak, magTwoStage(f, hz));
          for(size_t k = 0; k < BANDS; ++k){
            const double m = magTwoStage(f, T60Filter::getBandFrequency(k));
            if(isinf(t60[k]))
              infLoss = max(infLoss, -20 * log10(m));
            else
              finite = max(finite, t60Error(m, t60[k], delay));
          }
          CHECK(f->getMagnitude(404) <= 1 + 3e-6f);
          // off, the fit alone, as an EQ outside a loop may have it
          if(way == 0 && i == 0){
            f->setRampLength(0);
            f->setLimit(false);
            CHECK(!f->isLimit());
            double off = 0, on = 0;
            for(double hz = 1; hz < SR / 2; hz *= 1.002)
              off = max(off, magTwoStage(f, hz));
            f->setLimit(true);
            for(double hz = 1; hz < SR / 2; hz *= 1.002)
              on = max(on, magTwoStage(f, hz));
            debugMessage("max |H| - 1, limit off and on", (float)(off - 1), (float)(on - 1));
            CHECK(off > 1.004);
            CHECK(on <= 1 + 3e-6);
          }
          TwoStageT60Filter::destroy(f);
        }
      }
      debugMessage("max |H| - 1, frozen bands' loss dB, 2 s bands' error %", (float)(peak - 1),
                   (float)infLoss, (float)finite);
      CHECK(peak <= 1 + 3e-6);
      CHECK(infLoss < 0.15);
      CHECK(finite < 0.05);
      // random octaves frozen (40%) or at 0.3-20 s, delays 0.01-0.3 s: the
      // fit's own overshoot reached +40 dB
      Rng rng(11);
      double worst = 0;
      for(int t = 0; t < 300; ++t){
        float t60[BANDS];
        const float delay = (float)(rng.uniform(0.01, 0.3) * SR);
        for(size_t k = 0; k < BANDS; ++k)
          t60[k] = rng.uniform(0, 1) < 0.4 ? INFINITY : (float)exp(rng.uniform(log(0.3), log(20.0)));
        TwoStageT60Filter* f = TwoStageT60Filter::create(SR, delay, t60);
        for(double hz = 1; hz < SR / 2; hz *= 1.002)
          worst = max(worst, magTwoStage(f, hz));
        TwoStageT60Filter::destroy(f);
      }
      debugMessage("random frozen bands: max |H| - 1", (float)(worst - 1));
      CHECK(worst <= 1 + 3e-6);
    }
    {
      TEST("FDN and ModulatedFDN with near-infinite bands stay bounded over 10 minutes");
      // unlimited, from a unit impulse FDN<8> and ModulatedFDN<8> pass 100 by
      // 1 minute, the reads losing next to nothing at 31-500 Hz
      float frozen[BANDS], compensated[BANDS];
      for(size_t k = 0; k < BANDS; ++k){
        frozen[k] = k < BANDS / 2 ? INFINITY : 2.0f;
        compensated[k] = k < 8 ? 2.0f : 200.0f;
      }
      FDN<8>* f = FDN<8>::create(SR, frozen);
      ModulatedFDN<8>* m = ModulatedFDN<8>::create(SR, frozen);
      m->setModulation(14.4f, 2.5f);
      CHECK(m->isModulationCompensation());
      // the read loss made up takes 200 s octaves at 8 and 16 kHz to 0 dB per
      // pass, beside 2 s at 4 kHz: unlimited, the line filters reach +0.1 dB
      ModulatedFDN<8>* c = ModulatedFDN<8>::create(SR, compensated);
      c->setRampLength(0);
      c->setModulation(14.4f, 2.5f);
      CHECK(c->getModulationLoss(BANDS - 1) > 1);
      float h = 0;
      for(size_t i = 0; i < 8; ++i)
        for(float hz = 10; hz < SR / 2; hz *= 1.002f)
          h = max(h, c->getFilter(i)->getMagnitude(hz));
      debugMessage("compensated line filters: max |H| - 1", h - 1);
      CHECK(h <= 1 + 3e-6f);
      ModulatedFDN<8>::destroy(c);
      const size_t block = 32, second = (size_t)SR / block;
      float x[block] = {1}, y[block], z[block];
      float early[2] = {}, late[2] = {};
      bool finite = true;
      for(size_t b = 0; b < 600 * second; ++b){
        f->process(x, y, block);
        m->process(x, z, block);
        x[0] = 0;
        float py = 0, pz = 0;
        for(size_t i = 0; i < block; ++i){
          finite = finite && isfinite(y[i]) && isfinite(z[i]);
          py = max(py, fabsf(y[i]));
          pz = max(pz, fabsf(z[i]));
        }
        float* e = b < 10 * second ? early : b >= 540 * second ? late : NULL;
        if(e){
          e[0] = max(e[0], py);
          e[1] = max(e[1], pz);
        }
      }
      debugMessage("FDN peak, first 10 s, last minute", early[0], late[0]);
      debugMessage("ModulatedFDN peak, first 10 s, last minute", early[1], late[1]);
      CHECK(finite);
      CHECK(late[0] < early[0]);
      CHECK(late[1] < early[1]);
      FDN<8>::destroy(f);
      ModulatedFDN<8>::destroy(m);
    }
    {
      TEST("rendered impulse responses match the designs");
      // the realised filters, rounding and all, against the designs in double
      const size_t n = 1 << 15;
      float* x = new float[n];
      float* y = new float[n];
      Rng rng(4);
      double worst[4] = {0, 0, 0, 0};
      for(int t = 0; t < 12; ++t){
        float delay, t60[BANDS];
        randomProfile(rng, delay, t60);
        OnePoleT60Filter* op = OnePoleT60Filter::create(SR, delay, t60[0], t60[9]);
        ShelfT60Filter* sh = ShelfT60Filter::create(SR, delay, t60[0], t60[9]);
        TwoStageT60Filter* ts = TwoStageT60Filter::create(SR, delay, t60);
        ThreeBandT60Filter* tb = ThreeBandT60Filter::create(SR, delay, t60);
        T60Filter* filters[] = {op, sh, ts, tb};
        for(int d = 0; d < 4; ++d){
          memset(x, 0, n * sizeof(float));
          x[0] = 1;
          for(size_t i = 0; i < n; i += 32) // in blocks, as on the device
            filters[d]->process(x + i, y + i, 32);
          for(size_t k = 0; k < BANDS; ++k){
            double hz = T60Filter::getBandFrequency(k);
            double design = d == 0 ? mag1(op->getCoefficients(), hz)
              : d == 1 ? mag1(sh->getCoefficients(), hz)
              : d == 2 ? magTwoStage(ts, hz)
              : mag1(tb->getCoefficients(), hz) * mag1(tb->getCoefficients() + 3, hz);
            // the T60 change the rendering makes, in percent
            double rendered = 20 * log10(dft(y, n, hz)), designed = 20 * log10(design);
            worst[d] = max(worst[d], fabs(rendered / designed - 1) * 100);
          }
        }
        OnePoleT60Filter::destroy(op);
        ShelfT60Filter::destroy(sh);
        TwoStageT60Filter::destroy(ts);
        ThreeBandT60Filter::destroy(tb);
      }
      debugMessage("rendered vs designed T60 %", (float)worst[0], (float)worst[1], (float)worst[2]);
      debugMessage("three-band rendered vs designed T60 %", (float)worst[3]);
      CHECK(worst[0] < 0.005);
      CHECK(worst[1] < 0.005);
      CHECK(worst[2] < 0.005);
      CHECK(worst[3] < 0.005);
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
      TEST("three-band: block size does not change the output, ramping or not");
      float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
      float t60b[BANDS] = {1.0f, 1.0f, 0.9f, 0.8f, 0.8f, 0.7f, 0.6f, 0.5f, 0.4f, 0.3f};
      ThreeBandT60Filter* a = ThreeBandT60Filter::create(SR, 3000, t60);
      ThreeBandT60Filter* b = ThreeBandT60Filter::create(SR, 3000, t60);
      a->setRampLength(1000);
      b->setRampLength(1000);
      const size_t n = 4096;
      float* x = new float[n];
      float* ya = new float[n];
      float* yb = new float[n];
      Rng rng(6);
      for(size_t i = 0; i < n; ++i)
        x[i] = (float)rng.uniform(-1, 1);
      a->process(x, ya, 100);
      b->process(x, yb, 100);
      a->setT60(t60b);
      b->setT60(t60b);
      CHECK(a->isRamping());
      a->process(x + 100, ya + 100, n - 100);
      for(size_t i = 100; i < n; i += 7)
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
      ThreeBandT60Filter::destroy(a);
      ThreeBandT60Filter::destroy(b);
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
      auto threeBand = [&](ThreeBandT60Filter* f, size_t t){ if(t == 0){ f->setT60(fast); f->setCrossovers(500, 2000); } };
      for(size_t ramp : {(size_t)1024, (size_t)0}){
        OnePoleT60Filter* op = OnePoleT60Filter::create(SR, delay, slow[0], slow[9]);
        ShelfT60Filter* sh = ShelfT60Filter::create(SR, delay, slow[0], slow[9]);
        TwoStageT60Filter* ts = TwoStageT60Filter::create(SR, delay, slow);
        ThreeBandT60Filter* tb = ThreeBandT60Filter::create(SR, delay, slow);
        op->setRampLength(ramp);
        sh->setRampLength(ramp);
        ts->setRampLength(ramp);
        tb->setRampLength(ramp);
        float a = maxStep(op, hz, 9632, 4800, onePole);
        float b = maxStep(sh, hz, 9632, 4800, shelf);
        float c = maxStep(ts, hz, 9632, 4800, twoStage);
        float d = maxStep(tb, hz, 9632, 4800, threeBand);
        debugMessage("max step", a / bound, b / bound, c / bound);
        debugMessage("three-band max step", d / bound);
        if(ramp){
          CHECK(a < bound);
          CHECK(b < bound);
          CHECK(c < bound);
          CHECK(d < bound);
        }else{
          // the test can tell: jumping to the new design steps the output
          CHECK(a > 2 * bound);
          CHECK(b > 2 * bound);
          CHECK(c > 2 * bound);
          CHECK(d > 2 * bound);
        }
        OnePoleT60Filter::destroy(op);
        ShelfT60Filter::destroy(sh);
        TwoStageT60Filter::destroy(ts);
        ThreeBandT60Filter::destroy(tb);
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
    {
      TEST("two-stage: a design in slices renders as the one-shot design");
      // a takes each design in slices of random budgets, b at once in the
      // call where a's ends: until then both run the previous design and
      // its ramp, so their outputs agree to the bit throughout
      Rng rng(11);
      TwoStageT60Filter::Design work;
      size_t most = 0;
      for(int trial = 0; trial < 120; ++trial){
        float t60[BANDS], t60b[BANDS];
        const float delay = (float)rng.uniform(480, 14400);
        const float delayB = delay * (float)rng.uniform(0.8, 1.25);
        for(size_t k = 0; k < BANDS; ++k){
          t60[k] = (float)rng.uniform(0.2, 20);
          t60b[k] = (float)rng.uniform(0.2, 20);
        }
        // frozen octaves among finite ones (ModulatedFDN's make-up): the limit refits
        if(trial % 3 == 0)
          t60b[BANDS - 1] = INFINITY;
        if(trial % 6 == 0)
          t60b[BANDS - 2] = INFINITY;
        if(trial % 9 == 0)
          t60b[0] = INFINITY;
        TwoStageT60Filter* a = TwoStageT60Filter::create(SR, delay, t60);
        TwoStageT60Filter* b = TwoStageT60Filter::create(SR, delay, t60);
        if(trial % 10 == 9){
          a->setLimit(false);
          b->setLimit(false);
        }
        const size_t budget = trial % 4 == 0 ? 1 : 1 + (size_t)rng.uniform(0, 400);
        float x[16], ya[16], yb[16];
        bool same = true, kept = true;
        float before[BANDS];
        size_t steps = 0;
        for(int block = 0; block < 4000; ++block){
          for(size_t i = 0; i < 16; ++i)
            x[i] = (float)rng.uniform(-1, 1);
          if(block == 20){
            a->setT60(t60b, delay);
            b->setT60(t60b, delay);
          }
          if(block == 40){
            memcpy(before, a->getBandGains(), sizeof(before));
            a->beginT60(t60b, delayB, &work);
            CHECK(a->isDesigning());
          }
          if(a->isDesigning()){
            ++steps;
            if(a->designStep(budget)){
              CHECK(!a->isDesigning());
              b->setT60(t60b, delayB);
              same = same && memcmp(a->getBandGains(), b->getBandGains(), BANDS * sizeof(float)) == 0;
              same = same && memcmp(a->getShelfCoefficients(), b->getShelfCoefficients(), 3 * sizeof(float)) == 0;
            }else{
              kept = kept && memcmp(a->getBandGains(), before, sizeof(before)) == 0;
            }
          }
          a->process(x, ya, 16);
          b->process(x, yb, 16);
          same = same && memcmp(ya, yb, sizeof(ya)) == 0;
        }
        CHECK(same);
        CHECK(kept);
        CHECK(!a->isDesigning());
        CHECK(a->getT60()[3] == t60b[3]);
        if(budget == 1)
          most = max(most, steps);
        // any other setter drops a design in progress for its own
        a->beginT60(t60, delay, &work);
        a->designStep(1);
        a->setT60(t60b, delay);
        b->setT60(t60b, delay);
        CHECK(!a->isDesigning());
        CHECK(memcmp(a->getBandGains(), b->getBandGains(), BANDS * sizeof(float)) == 0);
        CHECK(a->designStep(1));
        TwoStageT60Filter::destroy(a);
        TwoStageT60Filter::destroy(b);
      }
      // at a unit a call, a design with limit refits takes hundreds of steps
      debugMessage("most steps at budget 1", (int)most);
      CHECK(most > 200);
    }
  }
};

