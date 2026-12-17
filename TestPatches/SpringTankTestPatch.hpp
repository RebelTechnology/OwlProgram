#include "TestPatch.hpp"
#include "SpringTank.h"

/*
 * Unit test for StretchedAllpassCascade and SpringTank (SpringTank.h).
 *
 * The cascade is allpass (unit magnitude, unit energy) for integer,
 * fractional and unit stretches; its group delay, from the impulse response,
 * is M k (1 - a) / (1 + a) at DC and follows the stretched-allpass formula
 * below the transition frequency. The tank's first arrival comes one period
 * after the input at DC, its echoes alternate in polarity, block lengths
 * give the same output, drip brightens it, and it stays bounded.
 *
 * The downsampled low branch (createDownsampled()): its resampler's round
 * trip is flat and delayed by its latency below fi / 4; the tank lands on
 * the nearest rational rate, stays allpass below fc (its magnitude the
 * lowpass's) and follows the full-rate chirp within owl-fx-kb's 5%
 * (papers/spring_valimaki2010_parker2011.md), the full-rate tank's within
 * 1% where both are exact, with the first arrival one period after the
 * input; echoes alternate, block lengths agree, and it stays bounded.
 *
 * The wide-band crossover form (SpringTankCrossover): Parker 2011's chirp
 * below fs / 4 (the M-section cascade's compressed twice in frequency),
 * the DC delay exact, no gain anywhere and the crossover dip bounded; in a
 * tank its DC period holds and its chirp is up to 31% off the full model's
 * (outside owl-fx-kb's 5%, as SpringTank.h explains). The downsampled
 * loop's read loss: its coefficient from the full-rate line's fraction (or
 * the modulated mean), and one pass within 7% of the full-rate linear
 * read's loss of the full-rate tank's magnitude, the delay unchanged. Both
 * options together: block lengths agree, the first arrival one period
 * after the input, bounded.
 */
class SpringTankTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // The DFT of h at w, and of n h[n] (for the group delay)
  static void dft(const float* h, size_t n, double w, double& re, double& im, double& nre, double& nim){
    re = im = nre = nim = 0;
    for(size_t i = 0; i < n; ++i){
      double c = cos(w * i), s = -sin(w * i);
      re += h[i] * c;
      im += h[i] * s;
      nre += i * h[i] * c;
      nim += i * h[i] * s;
    }
  }

  // Group delay of h at w radians per sample: Re(DFT(n h) / DFT(h))
  static double groupDelay(const float* h, size_t n, double w){
    double re, im, nre, nim;
    dft(h, n, w, re, im, nre, nim);
    return (nre * re + nim * im) / (re * re + im * im);
  }

  static double magnitudeDb(const float* h, size_t n, double w){
    double re, im, nre, nim;
    dft(h, n, w, re, im, nre, nim);
    return 10 * log10(re * re + im * im);
  }

  template<typename P>
  static void impulse(P* p, float* h, size_t n, size_t len){
    memset(h, 0, n * sizeof(float));
    h[0] = 1;
    for(size_t i = 0; i < n; i += len)
      p->process(h + i, min(len, n - i));
  }

  static void tankImpulse(SpringTank* t, float* h, size_t n, size_t len, float amplitude = 1){
    memset(h, 0, n * sizeof(float));
    h[0] = amplitude;
    for(size_t i = 0; i < n; i += len)
      t->process(h + i, h + i, min(len, n - i));
  }

  void checkCascade(size_t sections, float k, float a, size_t n, double gdTol){
    StretchedAllpassCascade* c = StretchedAllpassCascade::create(sections, k);
    c->setStretch(k);
    c->setCoefficient(a);
    float* h = new float[n];
    impulse(c, h, n, 32);
    double energy = 0;
    for(size_t i = 0; i < n; ++i)
      energy += (double)h[i] * h[i];
    CHECK_CLOSE(energy, 1.0, 1e-3);
    double worst = 0;
    for(int j = 0; j <= 64; ++j)
      worst = max(worst, fabs(magnitudeDb(h, n, M_PI * j / 64)));
    CHECK(worst < 0.01);
    // DC: exact for any stretch
    double dc = groupDelay(h, n, 0);
    CHECK_CLOSE(dc, c->getDcDelay(), 0.01 * c->getDcDelay());
    // up to 0.9 fc the stretch follows the integer-stretch formula within gdTol
    double fc = 0.5 / c->getStretch();
    double worstGd = 0;
    for(int j = 1; j <= 9; ++j){
      double w = 2 * M_PI * fc * j / 10;
      double measured = groupDelay(h, n, w);
      double expected = c->getGroupDelay((float)w);
      worstGd = max(worstGd, fabs(measured / expected - 1));
    }
    CHECK(worstGd < gdTol);
    if(fabs(energy - 1) > 1e-3 || worst >= 0.01 || worstGd >= gdTol)
      debugMessage("energy, |H| dB, group delay error", (float)energy, (float)worst, (float)worstGd);
    StretchedAllpassCascade::destroy(c);
    delete[] h;
  }

  // The tank's one-pass impulse response (an impulse of 0.01, -40 dB): no recirculation, modulation or wide-band chirps
  static void onePass(SpringTank* t, float fc, float* h, size_t n){
    t->setModulation(0, 0);
    t->setHighLevel(0);
    t->setPeriod(0.05f);
    t->setDecay(0.01f);
    t->setFc(fc);
    t->reset();
    // small: the drip's soft clip is linear to 1e-5
    tankImpulse(t, h, n, 32, 0.01f);
  }

  // The tank's 8th-order Butterworth at fc, at rate sr: its impulse response
  static void lowpassImpulse(float fc, float* h, size_t n, float sr = SR){
    BiquadFilter* lp = BiquadFilter::create(sr, SpringTank::LOWPASS_STAGES);
    for(size_t i = 0; i < SpringTank::LOWPASS_STAGES; ++i){
      float q = 1 / (2 * sinf((2 * i + 1) * (float)M_PI / (4 * SpringTank::LOWPASS_STAGES)));
      lp->getFilterStage(i).setLowPass(fc, q, sr);
    }
    memset(h, 0, n * sizeof(float));
    h[0] = 1;
    lp->process(h, h, n);
    BiquadFilter::destroy(lp);
  }

  void checkResampler(float fc, int32_t p, int32_t q){
    SpringTankResampler* r = SpringTankResampler::create(SR / (4 * 2000));
    r->setRatio(SR / (4 * fc));
    CHECK_EQUAL(r->getP(), p);
    CHECK_EQUAL(r->getQ(), q);
    const size_t n = 1 << 12;
    float* h = new float[n];
    float xi[32];
    memset(h, 0, n * sizeof(float));
    h[0] = 1;
    for(size_t i = 0; i < n; i += 32){
      size_t m = r->down(h + i, xi, 32);
      r->up(xi, m, h + i, 32);
    }
    // flat and linear phase up to fi / 4 (fc)
    double latency = (double)r->getLatency() * p / q;
    double worstDb = 0, worstGd = 0;
    for(int j = 0; j <= 20; ++j){
      double w = 2 * M_PI * fc * j / 20 / SR;
      worstDb = max(worstDb, fabs(magnitudeDb(h, n, w)));
      worstGd = max(worstGd, fabs(groupDelay(h, n, w) - latency));
    }
    CHECK(worstDb < 0.01);
    CHECK(worstGd < 0.01);
    if(worstDb >= 0.01 || worstGd >= 0.01)
      debugMessage("p, |H| dB, group delay error", (float)p, (float)worstDb, (float)worstGd);
    delete[] h;
    SpringTankResampler::destroy(r);
  }

  /**
   * The downsampled tank's one pass against the formula and the lowpass, and
   * the full-rate tank's; internal: its lowpass at fi (setInternalLowpass())
   */
  void checkDownsampled(float request, float gdTol, double fullTol, bool internal = false){
    const size_t n = 1 << 15;
    float* h = new float[n];
    float* lp = new float[n];
    float* lpi = new float[n];
    float* full = new float[n];
    SpringTank* t = SpringTank::createDownsampled(SR, 100, 0);
    t->setInternalLowpass(internal);
    CHECK_EQUAL(t->getInternalLowpass(), internal);
    onePass(t, request, h, n);
    float fc = t->getFc();
    lowpassImpulse(fc, lp, n);
    // the tank's own lowpass: at fs, or at fi, where w is w / ratio
    const double r = internal ? t->getRatio() : 1;
    lowpassImpulse(fc, lpi, n, SR * r);
    SpringTank* f = SpringTank::create(SR, 100, 0);
    onePass(f, fc, full, n);
    StretchedAllpassCascade* c = t->getCascade();
    // the cascade at the full rate: M k (1 - a) / (1 + a) at DC, k = fs / (2 fc)
    double k = SR / (2 * fc), a = c->getCoefficient();
    double line = 0.05 * SR - 100 * k * (1 - a) / (1 + a);
    double worstDb = 0, worstGd = 0, worstFull = 0;
    for(int j = 1; j <= 18; ++j){
      double w = 2 * M_PI * fc * j / 20 / SR;
      worstDb = max(worstDb, fabs(magnitudeDb(h, n, w) + 40 - magnitudeDb(lpi, n, w / r)));
      double lpd = groupDelay(lp, n, w);
      double measured = groupDelay(h, n, w) - groupDelay(lpi, n, w / r) / r - line;
      double expected = 100 * k * (1 - a * a) / (1 + 2 * a * cos(w * k) + a * a);
      worstGd = max(worstGd, fabs(measured / expected - 1));
      double reference = groupDelay(full, n, w) - lpd - line;
      worstFull = max(worstFull, fabs(measured / reference - 1));
    }
    CHECK(worstDb < 0.02);
    CHECK(worstGd < gdTol);
    CHECK(worstFull < fullTol);
    if(worstDb >= 0.02 || worstGd >= gdTol || worstFull >= fullTol)
      debugMessage("|H| dB, chirp error, against the full rate", (float)worstDb, (float)worstGd, (float)worstFull);
    SpringTank::destroy(t);
    SpringTank::destroy(f);
    delete[] h;
    delete[] lp;
    delete[] lpi;
    delete[] full;
  }

  /**
   * The crossover form's response against Parker's chirp (the M-section
   * cascade's, compressed twice in frequency below fs / 4) and its dip
   */
  void checkCrossover(size_t sections, float a, double dipDb, double gdTol){
    SpringTankCrossover* x = SpringTankCrossover::create(sections);
    x->setCoefficient(a);
    const size_t n = 1 << 14;
    float* h = new float[n];
    float* lr = new float[n];
    impulse(x, h, n, 32);
    // the crossover's own phase: the lowpass half, two Butterworth sections
    memset(lr, 0, n * sizeof(float));
    lr[0] = 1;
    for(int s = 0; s < 2; ++s){
      float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
      for(size_t i = 0; i < n; ++i){
        float y = SpringTankCrossover::G * (lr[i] + 2 * x1 + x2) - SpringTankCrossover::A2 * y2;
        x2 = x1;
        x1 = lr[i];
        y2 = y1;
        y1 = y;
        lr[i] = y;
      }
    }
    double worstDb = 0, peakDb = -1, worstGd = 0;
    for(int j = 0; j <= 100; ++j){
      double w = M_PI * j / 100;
      double m = magnitudeDb(h, n, w);
      worstDb = min(worstDb, m);
      peakDb = max(peakDb, m);
      if(j <= 30){
        double c = x->getCascade()->getGroupDelay((float)w) + groupDelay(lr, n, w);
        worstGd = max(worstGd, fabs(groupDelay(h, n, w) / c - 1));
      }
    }
    CHECK(worstDb > -dipDb);
    CHECK(peakDb < 0.001);
    CHECK(worstGd < gdTol);
    CHECK_CLOSE(groupDelay(h, n, 0), x->getDcDelay(), 0.001 * x->getDcDelay());
    // Parker's cascade: the stretch-1 cascade's DC delay, M (1 - a) / (1 + a)
    CHECK_CLOSE(x->getCascade()->getDcDelay(), (sections & ~1) * (1 - a) / (1 + a), 0.01f);
    if(worstDb <= -dipDb || peakDb >= 0.001 || worstGd >= gdTol)
      debugMessage("dip dB, peak dB, group delay error", (float)worstDb, (float)peakDb, (float)worstGd);
    SpringTankCrossover::destroy(x);
    delete[] h;
    delete[] lr;
  }

  SpringTankTestPatch(){
    {
      TEST("SpringTankCrossover: Parker's chirp below fs / 4, the crossover dip bounded");
      // to 0.3 fs / 2: the band above leaks in through the crossover, up to 1.7% off
      checkCrossover(200, -0.6f, 0.95, 0.02);
      checkCrossover(120, -0.6f, 0.65, 0.02);
      checkCrossover(76, -0.6f, 0.45, 0.02);
      checkCrossover(96, -0.4f, 0.75, 0.02);
      checkCrossover(41, -0.6f, 0.5, 0.02); // M / 2 = 20 sections, odd M
    }
    {
      TEST("SpringTank crossover: the wide-band period, and its chirp against the full model's");
      const size_t n = 1 << 13;
      float* h = new float[n];
      float* full = new float[n];
      SpringTank* t = SpringTank::create(SR, 100, 200, 2000, 0.1f, true);
      SpringTank* f = SpringTank::create(SR, 100, 200);
      CHECK(t->getHighCrossover() != NULL);
      CHECK(f->getHighCrossover() == NULL);
      CHECK_EQUAL(t->getHighCascade()->getSections(), (size_t)100);
      SpringTank* tanks[2] = {t, f};
      float* out[2] = {h, full};
      for(int i = 0; i < 2; ++i){
        // the wide-band branch alone: one pass, the low chirps 60 dB down
        tanks[i]->setModulation(0, 0);
        tanks[i]->setPeriod(0.056f);
        tanks[i]->setDecay(0.01f);
        tanks[i]->setHighLevel(1000);
        tanks[i]->reset();
        tankImpulse(tanks[i], out[i], n, 32, 0.001f);
      }
      CHECK_CLOSE(t->getHighDelay() + t->getHighCrossover()->getDcDelay(),
                  0.056f * SR / SpringTank::HIGH_PERIOD_RATIO, 0.01f);
      double period = 0.056 * SR / SpringTank::HIGH_PERIOD_RATIO;
      CHECK_CLOSE(groupDelay(h, n, 0), period, 0.002 * period);
      // the full model's chirp, compressed: up to 31% shorter (owl-fx-kb's 5% does not hold)
      double worst = 0;
      for(int j = 1; j <= 90; ++j){
        double w = M_PI * j / 100;
        worst = max(worst, fabs(groupDelay(h, n, w) / groupDelay(full, n, w) - 1));
      }
      CHECK(worst > 0.2 && worst < 0.32);
      if(worst <= 0.2 || worst >= 0.32)
        debugMessage("crossover against the full wide-band chirp, worst", (float)worst);
      SpringTank::destroy(t);
      SpringTank::destroy(f);
      delete[] h;
      delete[] full;
    }
    {
      TEST("SpringTank downsampled: the read loss matches the full-rate linear read's");
      const size_t n = 1 << 15;
      float* h = new float[n];
      float* full = new float[n];
      float* lossless = new float[n];
      SpringTank* t = SpringTank::createDownsampled(SR, 100, 0);
      onePass(t, 4300, lossless, n);
      CHECK_EQUAL(t->getReadLossCoefficient(), 0.0f);
      t->setReadLoss(true);
      CHECK(t->getReadLoss());
      onePass(t, 4300, h, n);
      float fc = t->getFc();
      SpringTank* f = SpringTank::create(SR, 100, 0);
      onePass(f, fc, full, n);
      // depth 0: the full-rate line's own fraction
      double k = SR / (2 * fc), a = 0.75;
      double d = 0.05 * SR - 100 * k * (1 - a) / (1 + a);
      double fr = d - floor(d);
      double wc = 2 * M_PI * fc / SR;
      double b = (1 - sqrt(1 - 2 * fr * (1 - fr) * (1 - cos(wc)))) / 2;
      CHECK_CLOSE(t->getReadLossCoefficient(), (float)b, 1e-4f);
      double worst = 0, worstDelay = 0, lossAtFc = 0;
      for(int j = 1; j <= 18; ++j){
        double w = 2 * M_PI * fc * j / 20 / SR;
        worst = max(worst, fabs(magnitudeDb(h, n, w) - magnitudeDb(full, n, w)));
        worstDelay = max(worstDelay, fabs(groupDelay(h, n, w) - groupDelay(lossless, n, w)));
        lossAtFc = magnitudeDb(lossless, n, w) - magnitudeDb(h, n, w);
      }
      // within 7% of the read's loss at 0.9 fc (0.28 dB here); the delay unchanged
      CHECK(lossAtFc > 0.05);
      CHECK(worst < 0.07 * lossAtFc);
      CHECK(worstDelay < 0.01);
      if(worst >= 0.07 * lossAtFc || worstDelay >= 0.01 || lossAtFc <= 0.05)
        debugMessage("loss at 0.9 fc, against the full rate dB, delay", (float)lossAtFc, (float)worst, (float)worstDelay);
      // modulated: f (1 - f) averaged, 1/6 over whole samples
      t->setModulation(1, 100);
      b = (1 - sqrt(1 - 2 * (1.0 / 6) * (1 - cos(wc)))) / 2;
      CHECK_CLOSE(t->getReadLossCoefficient(), (float)b, 1e-4f);
      t->setReadLoss(false);
      CHECK_EQUAL(t->getReadLossCoefficient(), 0.0f);
      SpringTank::destroy(t);
      SpringTank::destroy(f);
      delete[] h;
      delete[] full;
      delete[] lossless;
    }
    {
      TEST("SpringTank both options: block lengths agree, bounded, first arrival one period after the input");
      const size_t n = 6000;
      float* ref = new float[n];
      float* y = new float[n];
      SpringTank* t = SpringTank::createDownsampled(SR, 40, 60, 2000, 0.1f, true);
      t->setReadLoss(true);
      t->setModulation(0, 0);
      t->setPeriod(0.03f);
      t->setDrip(0.5f);
      t->reset();
      tankImpulse(t, ref, n, 32, 0.9f);
      const size_t lens[] = {1, 7, 16, 33, 64, 128};
      for(size_t len : lens){
        t->reset();
        tankImpulse(t, y, n, len, 0.9f);
        float diff = 0;
        for(size_t i = 0; i < n; ++i)
          diff = max(diff, fabsf(y[i] - ref[i]));
        CHECK(diff < 1e-5f);
        if(diff >= 1e-5f)
          debugMessage("block length, max difference", (float)len, diff);
      }
      SpringTank::destroy(t);
      t = SpringTank::createDownsampled(SR, 100, 0, 2000, 0.1f, true);
      t->setReadLoss(true);
      const size_t m = 1 << 14;
      float* h = new float[m];
      onePass(t, 4300, h, m);
      CHECK_CLOSE(groupDelay(h, m, 0) / SR, 0.0502, 0.0003);
      SpringTank::destroy(t);
      t = SpringTank::createDownsampled(SR, 100, 200, 2000, 0.1f, true);
      t->setReadLoss(true);
      t->setDecay(30);
      t->setDrip(1);
      float x[32];
      RandomSource rng(7);
      float peak = 0;
      bool finite = true;
      for(int b = 0; b < (int)(4 * SR / 32); ++b){
        for(size_t i = 0; i < 32; ++i)
          x[i] = b < (int)(SR / 32) ? rng.nextBipolar() : 0;
        t->process(x, x, 32);
        for(size_t i = 0; i < 32; ++i){
          finite = finite && x[i] == x[i] && fabsf(x[i]) < 1e6f;
          peak = max(peak, fabsf(x[i]));
        }
      }
      CHECK(finite);
      CHECK(peak < 20);
      SpringTank::destroy(t);
      delete[] ref;
      delete[] y;
      delete[] h;
    }
    {
      TEST("StretchedAllpassCascade: allpass, DC and chirp group delay");
      checkCascade(20, 6, 0.75f, 1 << 13, 1e-3);     // integer stretch
      checkCascade(20, 5.58f, 0.75f, 1 << 13, 0.025); // fractional: Thiran, 4300 Hz
      checkCascade(20, 7.5f, 0.75f, 1 << 13, 0.05);  // d = 0.5, the worst fraction
      checkCascade(20, 2.3f, 0.6f, 1 << 12, 0.3);    // short stretches lose accuracy
      checkCascade(50, 1, -0.6f, 1 << 12, 1e-3);     // the wide-band branch
    }
    {
      TEST("StretchedAllpassCascade: one section, integer stretch, exact response");
      // (a + z^-3) / (1 + a z^-3): a, then (1 - a^2)(-a)^(j-1) at 3j
      StretchedAllpassCascade* c = StretchedAllpassCascade::create(1, 3);
      c->setStretch(3);
      c->setCoefficient(0.5f);
      float h[16];
      impulse(c, h, 16, 5);
      bool exact = true;
      for(int i = 0; i < 16; ++i){
        float e = i == 0 ? 0.5f : i % 3 ? 0 : 0.75f * powf(-0.5f, i / 3 - 1);
        exact = exact && fabsf(h[i] - e) < 1e-6f;
      }
      CHECK(exact);
      // stretch below 1.5 is 1, above the maximum the maximum
      c->setStretch(1.2f);
      CHECK_EQUAL(c->getStretch(), 1.0f);
      c->setStretch(9);
      CHECK_EQUAL(c->getStretch(), 3.0f);
      StretchedAllpassCascade::destroy(c);
    }
    {
      TEST("SpringTank: Fc and period settings");
      SpringTank* t = SpringTank::create(SR, 100, 200);
      t->setFc(4300);
      CHECK_CLOSE(t->getFc(), 4300.0f, 0.5f);
      CHECK_CLOSE(t->getCascade()->getStretch(), SR / 8600, 1e-4f);
      t->setFc(500); // below minFc: clamped to the deepest stretch
      CHECK_CLOSE(t->getFc(), 2000.0f, 0.5f);
      t->setFc(4300);
      t->setPeriod(0.056f);
      CHECK_CLOSE(t->getDelay() + t->getCascade()->getDcDelay(), 0.056f * SR, 0.01f);
      CHECK_CLOSE(t->getHighDelay() + t->getHighCascade()->getDcDelay(),
                  0.056f * SR / SpringTank::HIGH_PERIOD_RATIO, 0.01f);
      t->setDecay(2);
      CHECK_CLOSE(t->getFeedback(), -powf(10, -3 * 0.056f / 2), 1e-5f);
      CHECK(t->getHighFeedback() < 0 && t->getHighFeedback() > t->getFeedback());
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank: first arrival one period after the input, at DC");
      SpringTank* t = SpringTank::create(SR, 100, 0);
      t->setModulation(0, 0);
      t->setPeriod(0.05f);
      t->setDecay(0.01f); // no recirculation
      t->reset();
      const size_t n = 1 << 14;
      float* h = new float[n];
      tankImpulse(t, h, n, 32, 0.1f);
      double dc = groupDelay(h, n, 0) / SR;
      // plus the lowpass's DC group delay, about 0.2 ms at 4300 Hz
      CHECK_CLOSE(dc, 0.0502, 0.0003);
      double gain = 0;
      for(size_t i = 0; i < n; ++i)
        gain += h[i];
      CHECK_CLOSE(gain, 0.1, 1e-4);
      delete[] h;
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank: echoes alternate in polarity");
      SpringTank* t = SpringTank::create(SR, 100, 0);
      t->setModulation(0, 0);
      t->setPeriod(0.05f);
      t->setDecay(3);
      t->reset();
      const size_t n = 4 * 2400;
      float* h = new float[n];
      tankImpulse(t, h, n, 32);
      // DC content of each period: the sum over a period, about g^j
      double first = 0, second = 0;
      for(size_t i = 1200; i < 3600; ++i)
        first += h[i];
      for(size_t i = 3600; i < 6000; ++i)
        second += h[i];
      CHECK(first > 0.5);
      CHECK(second < -0.5);
      delete[] h;
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank: block lengths give the same output (no modulation)");
      const size_t n = 6000;
      float* ref = new float[n];
      float* y = new float[n];
      SpringTank* t = SpringTank::create(SR, 40, 60);
      t->setModulation(0, 0);
      t->setPeriod(0.03f);
      t->setDrip(0.5f);
      t->reset();
      tankImpulse(t, ref, n, 32, 0.9f);
      const size_t lens[] = {1, 7, 16, 33, 64, 128};
      for(size_t len : lens){
        t->reset();
        tankImpulse(t, y, n, len, 0.9f);
        float diff = 0;
        for(size_t i = 0; i < n; ++i)
          diff = max(diff, fabsf(y[i] - ref[i]));
        CHECK(diff < 1e-5f);
        if(diff >= 1e-5f)
          debugMessage("block length, max difference", (float)len, diff);
      }
      delete[] ref;
      delete[] y;
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank: drip lifts the high end");
      const size_t n = 1 << 14;
      float* h = new float[n];
      SpringTank* t = SpringTank::create(SR, 100, 200);
      t->setModulation(0, 0);
      double band[2];
      for(int d = 0; d < 2; ++d){
        t->setDrip(d);
        t->reset();
        tankImpulse(t, h, n, 32, 0.01f);
        double lo = 0, hi = 0;
        for(int j = 0; j < 8; ++j){
          lo += pow(10, magnitudeDb(h, n, 2 * M_PI * (100 + 25 * j) / SR) / 10);
          hi += pow(10, magnitudeDb(h, n, 2 * M_PI * (3000 + 100 * j) / SR) / 10);
        }
        band[d] = 10 * log10(hi / lo);
      }
      CHECK(band[1] - band[0] > 9);
      delete[] h;
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank: bounded at long decay, full drip and modulation");
      SpringTank* t = SpringTank::create(SR, 100, 200);
      t->setDecay(30);
      t->setDrip(1);
      const size_t len = 32;
      float x[len];
      RandomSource rng(7);
      float peak = 0;
      bool finite = true;
      for(int b = 0; b < (int)(4 * SR / len); ++b){
        for(size_t i = 0; i < len; ++i)
          x[i] = b < (int)(SR / len) ? rng.nextBipolar() : 0;
        t->process(x, x, len);
        for(size_t i = 0; i < len; ++i){
          finite = finite && x[i] == x[i] && fabsf(x[i]) < 1e6f;
          peak = max(peak, fabsf(x[i]));
        }
      }
      CHECK(finite);
      CHECK(peak < 20);
      if(!finite || peak >= 20)
        debugMessage("peak", peak);
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTankResampler: the round trip is flat, delayed by its latency, below fi / 4");
      checkResampler(3000, 4, 1);
      checkResampler(5000, 12, 5);
      checkResampler(4300, 39, 14);
      checkResampler(2000, 6, 1);
    }
    {
      TEST("SpringTankSincRead: a paired read is the two reads");
      DelayLine<NO_INTERPOLATION>* line = DelayLine<NO_INTERPOLATION>::create(1024);
      SpringTankSincRead* s = SpringTankSincRead::create();
      RandomSource rng(3);
      float x[16], a[16], b[16], pa[16], pb[16];
      bool same = true;
      float d = 300.2f;
      for(int k = 0; k < 200; ++k){
        DelayTime begin(d), end(d + 0.77f);
        s->read(*line, a, 16, begin, end);
        s->read(*line, b, 16, DelayTime(begin.samples - 12, begin.fraction),
                DelayTime(end.samples - 12, end.fraction));
        s->read(*line, pa, pb, 12, 16, begin, end);
        for(size_t i = 0; i < 16; ++i)
          same = same && a[i] == pa[i] && b[i] == pb[i];
        for(size_t i = 0; i < 16; ++i)
          x[i] = rng.nextBipolar();
        line->write(x, 16);
        d += 0.77f;
      }
      CHECK(same);
      SpringTankSincRead::destroy(s);
      DelayLine<NO_INTERPOLATION>::destroy(line);
    }
    {
      TEST("SpringTank downsampled: rates, Fc and period settings");
      SpringTank* t = SpringTank::createDownsampled(SR, 100, 200);
      t->setFc(4300);
      CHECK_CLOSE(t->getFc(), SR * 14 / (4 * 39), 0.01f);
      CHECK_CLOSE(t->getRatio(), 14.0f / 39, 1e-6f);
      CHECK_EQUAL(t->getCascade()->getStretch(), 2.0f);
      t->setFc(3000);
      CHECK_EQUAL(t->getFc(), 3000.0f);
      t->setFc(5000);
      CHECK_CLOSE(t->getFc(), 5000.0f, 0.01f);
      t->setFc(500); // below minFc
      CHECK_CLOSE(t->getFc(), 2000.0f, 0.01f);
      t->setFc(20000); // above fs / 8
      CHECK_CLOSE(t->getFc(), SR / 8, 0.01f);
      t->setFc(4300);
      t->setPeriod(0.056f);
      CHECK_CLOSE(t->getDelay() + t->getCascade()->getDcDelay() / t->getRatio(), 0.056f * SR, 0.05f);
      t->setDecay(2);
      CHECK_CLOSE(t->getFeedback(), -powf(10, -3 * 0.056f / 2), 1e-5f);
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank downsampled: allpass below fc, the full-rate chirp");
      // the full rate's fractional stretches are 2% off at 4300 Hz and 5000 Hz
      checkDownsampled(3000, 0.001f, 0.001);
      checkDownsampled(4300, 0.001f, 0.03);
      checkDownsampled(5000, 0.001f, 0.03);
    }
    {
      TEST("SpringTank downsampled, internal lowpass: allpass below fc, the full-rate chirp");
      checkDownsampled(3000, 0.001f, 0.001, true);
      checkDownsampled(4000, 0.001f, 0.03, true);
      checkDownsampled(4300, 0.001f, 0.03, true);
    }
    {
      TEST("SpringTank internal lowpass: block lengths agree, first arrival one period after the input, the fs lowpass's response near");
      const size_t n = 6000;
      float* ref = new float[n];
      float* y = new float[n];
      SpringTank* t = SpringTank::createDownsampled(SR, 40, 60);
      t->setInternalLowpass(true);
      t->setReadLoss(true);
      t->setModulation(0, 0);
      t->setPeriod(0.03f);
      t->setDrip(0.5f);
      t->reset();
      tankImpulse(t, ref, n, 32, 0.9f);
      const size_t lens[] = {1, 7, 16, 33, 64, 128};
      for(size_t len : lens){
        t->reset();
        tankImpulse(t, y, n, len, 0.9f);
        float diff = 0;
        for(size_t i = 0; i < n; ++i)
          diff = max(diff, fabsf(y[i] - ref[i]));
        CHECK(diff < 1e-5f);
        if(diff >= 1e-5f)
          debugMessage("block length, max difference", (float)len, diff);
      }
      SpringTank::destroy(t);
      // the full-rate tank has no internal rate
      t = SpringTank::create(SR, 10, 0);
      t->setInternalLowpass(true);
      CHECK(!t->getInternalLowpass());
      SpringTank::destroy(t);
      t = SpringTank::createDownsampled(SR, 100, 0);
      const size_t m = 1 << 15;
      float* h = new float[m];
      float* hf = new float[m];
      onePass(t, 4000, hf, m);
      t->setInternalLowpass(true);
      onePass(t, 4000, h, m);
      CHECK_CLOSE(groupDelay(h, m, 0) / SR, 0.0502, 0.0003);
      // up to 0.9 fc, within 0.4 dB of the fs lowpass (less loss: 0.33 dB for 0.70); above, steeper
      double worst = 0;
      for(int j = 1; j <= 18; ++j){
        double w = 2 * M_PI * 4000 * j / 20 / SR;
        worst = max(worst, fabs(magnitudeDb(h, m, w) - magnitudeDb(hf, m, w)));
      }
      CHECK(worst < 0.4);
      double w2 = 2 * M_PI * 6000 / SR;
      CHECK(magnitudeDb(h, m, w2) < magnitudeDb(hf, m, w2) - 3);
      if(worst >= 0.4)
        debugMessage("internal against the fs lowpass below 0.9 fc, dB", (float)worst);
      SpringTank::destroy(t);
      delete[] ref;
      delete[] y;
      delete[] h;
      delete[] hf;
    }
    {
      TEST("SpringTank downsampled: first arrival one period after the input, at DC");
      SpringTank* t = SpringTank::createDownsampled(SR, 100, 0);
      const size_t n = 1 << 14;
      float* h = new float[n];
      onePass(t, 4300, h, n);
      double dc = groupDelay(h, n, 0) / SR;
      CHECK_CLOSE(dc, 0.0502, 0.0003);
      double gain = 0;
      for(size_t i = 0; i < n; ++i)
        gain += h[i];
      CHECK_CLOSE(gain, 0.01, 1e-5);
      delete[] h;
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank downsampled: echoes alternate in polarity");
      SpringTank* t = SpringTank::createDownsampled(SR, 100, 0);
      t->setModulation(0, 0);
      t->setPeriod(0.05f);
      t->setDecay(3);
      t->reset();
      const size_t n = 4 * 2400;
      float* h = new float[n];
      tankImpulse(t, h, n, 32);
      double first = 0, second = 0;
      for(size_t i = 1200; i < 3600; ++i)
        first += h[i];
      for(size_t i = 3600; i < 6000; ++i)
        second += h[i];
      CHECK(first > 0.5);
      CHECK(second < -0.5);
      delete[] h;
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank downsampled: block lengths give the same output (no modulation)");
      const size_t n = 6000;
      float* ref = new float[n];
      float* y = new float[n];
      SpringTank* t = SpringTank::createDownsampled(SR, 40, 60);
      t->setModulation(0, 0);
      t->setPeriod(0.03f);
      t->setDrip(0.5f);
      t->reset();
      tankImpulse(t, ref, n, 32, 0.9f);
      const size_t lens[] = {1, 7, 16, 33, 64, 128};
      for(size_t len : lens){
        t->reset();
        tankImpulse(t, y, n, len, 0.9f);
        float diff = 0;
        for(size_t i = 0; i < n; ++i)
          diff = max(diff, fabsf(y[i] - ref[i]));
        CHECK(diff < 1e-5f);
        if(diff >= 1e-5f)
          debugMessage("block length, max difference", (float)len, diff);
      }
      delete[] ref;
      delete[] y;
      SpringTank::destroy(t);
    }
    {
      TEST("SpringTank downsampled: bounded at long decay, full drip and modulation");
      SpringTank* t = SpringTank::createDownsampled(SR, 100, 200);
      t->setDecay(30);
      t->setDrip(1);
      const size_t len = 32;
      float x[len];
      RandomSource rng(7);
      float peak = 0;
      bool finite = true;
      for(int b = 0; b < (int)(4 * SR / len); ++b){
        for(size_t i = 0; i < len; ++i)
          x[i] = b < (int)(SR / len) ? rng.nextBipolar() : 0;
        t->process(x, x, len);
        for(size_t i = 0; i < len; ++i){
          finite = finite && x[i] == x[i] && fabsf(x[i]) < 1e6f;
          peak = max(peak, fabsf(x[i]));
        }
      }
      CHECK(finite);
      CHECK(peak < 20);
      if(!finite || peak >= 20)
        debugMessage("peak", peak);
      SpringTank::destroy(t);
    }
  }
};
