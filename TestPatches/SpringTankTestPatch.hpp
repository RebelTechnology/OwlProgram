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

  // The tank's 8th-order Butterworth at fc: its impulse response
  static void lowpassImpulse(float fc, float* h, size_t n){
    BiquadFilter* lp = BiquadFilter::create(SR, SpringTank::LOWPASS_STAGES);
    for(size_t i = 0; i < SpringTank::LOWPASS_STAGES; ++i){
      float q = 1 / (2 * sinf((2 * i + 1) * (float)M_PI / (4 * SpringTank::LOWPASS_STAGES)));
      lp->getFilterStage(i).setLowPass(fc, q, SR);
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

  /** The downsampled tank's one pass against the formula and the lowpass, and the full-rate tank's */
  void checkDownsampled(float request, float gdTol, double fullTol){
    const size_t n = 1 << 15;
    float* h = new float[n];
    float* lp = new float[n];
    float* full = new float[n];
    SpringTank* t = SpringTank::createDownsampled(SR, 100, 0);
    onePass(t, request, h, n);
    float fc = t->getFc();
    lowpassImpulse(fc, lp, n);
    SpringTank* f = SpringTank::create(SR, 100, 0);
    onePass(f, fc, full, n);
    StretchedAllpassCascade* c = t->getCascade();
    // the cascade at the full rate: M k (1 - a) / (1 + a) at DC, k = fs / (2 fc)
    double k = SR / (2 * fc), a = c->getCoefficient();
    double line = 0.05 * SR - 100 * k * (1 - a) / (1 + a);
    double worstDb = 0, worstGd = 0, worstFull = 0;
    for(int j = 1; j <= 18; ++j){
      double w = 2 * M_PI * fc * j / 20 / SR;
      worstDb = max(worstDb, fabs(magnitudeDb(h, n, w) + 40 - magnitudeDb(lp, n, w)));
      double lpd = groupDelay(lp, n, w);
      double measured = groupDelay(h, n, w) - lpd - line;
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
    delete[] full;
  }

  SpringTankTestPatch(){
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
