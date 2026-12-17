#include "TestPatch.hpp"
#include "FDN.h"
#include "FDNTestTools.h"

/*
 * Unit test for FDNToneCorrector.h, an FDN's tone corrector:
 *
 *   corrector    |T| times the make-up is sqrt(E(1 kHz) / E) within 0.05 dB
 *                at every band, E the loop's energy sum; within 0.5 dB of
 *                Jot's sqrt(T60(1 kHz) / T60) for long T60s; flat for equal
 *                T60s
 */
class FDNToneCorrectorTestPatch : public TestPatch, public FDNTestTools {
public:
  void testCorrector(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    FDN<8>* f = FDN<8>::create(SR, t60);
    CHECK(!f->getCorrector(0)->isLimit());
    CHECK(!f->getCorrector(1)->isLimit());
    CHECK(f->getFilter(0)->isLimit());
    double worst = 0;
    for(size_t k = 0; k < BANDS; ++k){
      float m = f->getCorrector(0)->getMagnitude(T60Filter::getBandFrequency(k)) * f->getCorrectorGain();
      double want = 10 * log10(energy(f, t60[5]) / energy(f, t60[k]));
      worst = max(worst, fabs(20 * log10((double)m) - want));
    }
    debugMessage("corrector worst dB", (float)worst);
    CHECK(worst < 0.05);
    // long T60s: Jot's T60 ratio
    float slow[BANDS];
    for(size_t k = 0; k < BANDS; ++k)
      slow[k] = 10 * t60[k];
    f->setT60(slow);
    worst = 0;
    for(size_t k = 0; k < BANDS; ++k){
      float m = f->getCorrector(0)->getMagnitude(T60Filter::getBandFrequency(k)) * f->getCorrectorGain();
      worst = max(worst, fabs(20 * log10((double)m) - 10 * log10((double)slow[5] / slow[k])));
    }
    debugMessage("corrector vs Jot, long T60s, dB", (float)worst);
    CHECK(worst < 0.5);
    f->setT60(1.5f);
    float dev = 0;
    for(float hz = 20; hz < 20000; hz *= 1.1f)
      dev = max(dev, fabsf(f->getCorrector(1)->getMagnitude(hz) * f->getCorrectorGain() - 1));
    CHECK(dev < 1e-4f);
    FDN<8>::destroy(f);

    FDN<8, ShelfT60Filter>* s = FDN<8, ShelfT60Filter>::create(SR, t60);
    float lo = s->getCorrector(0)->getMagnitude(0) * s->getCorrectorGain();
    float hi = s->getCorrector(0)->getMagnitude(SR / 2) * s->getCorrectorGain();
    CHECK_CLOSE(20 * log10f(lo), (float)(10 * log10(energy(s, t60[5]) / energy(s, t60[0]))), 0.01f);
    CHECK_CLOSE(20 * log10f(hi), (float)(10 * log10(energy(s, t60[5]) / energy(s, t60[9]))), 0.01f);
    FDN<8, ShelfT60Filter>::destroy(s);
  }

  FDNToneCorrectorTestPatch(){
    {
      TEST("tone corrector");
      testCorrector();
    }
  }
};
