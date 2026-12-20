#include "TestPatch.hpp"
#include "FDN.h"
#include "FDNTestTools.h"

/*
 * Unit test for FDNCoupling.h, the grouped FDN (G > 1):
 *
 *   coupling     setCoupling() gives an orthogonal Phi (the rotation at
 *                G = 2), the identity at 0
 *   lossless     coupled groups keep an impulse's energy within 1e-4 dB
 *                over 2 s (Hadamard, TVMatrix and dense blocks)
 *   groups       each line's filter gives its group's T60s within 0.2%;
 *                each uncoupled group decays at its T60 within 1% and
 *                leaves the other silent; group gains scale b and c
 *   two slopes   a 0.4 s chamber weakly coupled into a 3 s hall: the
 *                chamber's energy, then the total, decay at each within 3%
 */
class FDNCouplingTestPatch : public TestPatch, public FDNTestTools {
public:
  // Phi from setCoupling() is orthogonal, the rotation at G = 2, the identity at 0
  template<size_t G>
  void testCouplingMatrix(){
    GroupedFDN<16, G>* f = GroupedFDN<16, G>::create(SR);
    const float* phi = f->getCouplingMatrix();
    f->setCoupling(0.7f);
    float worst = 0;
    for(size_t g = 0; g < G; ++g)
      for(size_t h = 0; h < G; ++h){
        float dot = 0;
        for(size_t k = 0; k < G; ++k)
          dot += phi[g * G + k] * phi[h * G + k];
        worst = max(worst, fabsf(dot - (g == h ? 1.0f : 0.0f)));
      }
    CHECK(worst < 1e-6f);
    if(G == 2){
      CHECK_CLOSE(phi[0], cosf(0.7f), 1e-7f);
      CHECK_CLOSE(phi[1], sinf(0.7f), 1e-7f);
      CHECK_CLOSE(phi[2], -sinf(0.7f), 1e-7f);
    }
    f->setCoupling(0);
    for(size_t g = 0; g < G * G; ++g)
      CHECK_EQUAL(phi[g], g % (G + 1) == 0 ? 1.0f : 0.0f);
    GroupedFDN<16, G>::destroy(f);
  }

  // coupled groups in lossless mode keep the energy, as FDN<N> does
  template<size_t N, size_t G>
  void testGroupedLossless(){
    for(int mode = 0; mode < 3; ++mode){
      GroupedFDN<N, G>* f = GroupedFDN<N, G>::create(SR);
      f->setLossless(true);
      f->setCoupling(0.3f);
      if(mode == 2){
        float a[(N / G) * (N / G)];
        randomOrthogonal<N / G>(a, 5);
        f->setMatrix(a);
      }
      if(mode == 1){
        f->setTimeVarying(true);
        for(size_t g = 0; g < G; ++g){
          f->getTVMatrix(g).setRate(1.0f + g);
          f->getTVMatrix(g).setDepth(1.0f);
        }
      }
      impulse(f, 3200);
      double e0 = stored(f);
      impulse(f, (size_t)(2 * SR) - 3200, NULL, false);
      double drift = fabs(10 * log10(stored(f) / e0));
      debugMessage("grouped lossless N, G, drift dB", (float)N, (float)G, (float)drift);
      CHECK(e0 > 0.1);
      CHECK(drift < 1e-4);
      GroupedFDN<N, G>::destroy(f);
    }
  }

  // uncoupled groups: each group's filters and decay follow its own T60s,
  // and a group fed nothing stays silent; the group gains scale b and c
  void testGroups(){
    const float hall[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const float room[BANDS] = {0.8f, 0.8f, 0.7f, 0.7f, 0.6f, 0.5f, 0.4f, 0.3f, 0.3f, 0.2f};
    typedef GroupedFDN<8, 2> Net;
    Net* f = Net::create(SR);
    f->setRampLength(0);
    f->setGroupT60(0, room);
    f->setGroupT60(1, hall);
    double worst = 0;
    for(size_t i = 0; i < 8; ++i){
      const float* t60 = i < 4 ? room : hall;
      for(size_t k = 0; k < BANDS; ++k){
        float g = f->getFilter(i)->getMagnitude(T60Filter::getBandFrequency(k));
        float achieved = T60Filter::t60(20 * log10f(g), (float)f->getDelay(i), SR);
        worst = max(worst, (double)fabsf(achieved / t60[k] - 1));
      }
    }
    debugMessage("grouped filters, worst T60 error %", (float)(worst * 100));
    CHECK(worst < 0.002);
    CHECK(f->getGroupT60(1)[0] == 3.0f && f->getT60()[0] == 0.8f);

    // each group alone, flat T60s: its stored energy falls 60 dB per its T60
    const float t60s[2] = {0.4f, 1.5f};
    for(size_t fed = 0; fed < 2; ++fed){
      f->reset();
      f->setGroupT60(0, t60s[0]);
      f->setGroupT60(1, t60s[1]);
      f->setGroupInputGain(fed, 1);
      f->setGroupInputGain(1 - fed, 0);
      impulse(f, 4800);
      double e1 = stored(f, 4 * fed, 4);
      impulse(f, 19200, NULL, false);
      double e2 = stored(f, 4 * fed, 4);
      double measured = 60 / (-10 * log10(e2 / e1) / (19200 / SR));
      debugMessage("grouped decay, group, T60", (float)fed, (float)measured);
      CHECK(fabs(measured / t60s[fed] - 1) < 0.01);
      CHECK(stored(f, 4 * (1 - fed), 4) == 0);
    }
    // group 1 fed, its output gain 0: silence
    f->reset();
    f->setGroupOutputGain(1, 0);
    float y[4800];
    impulse(f, 4800, y);
    float peak = 0;
    for(size_t n = 0; n < 4800; ++n)
      peak = max(peak, fabsf(y[n]));
    CHECK(peak == 0);
    CHECK(f->getGroupInputGain(0) == 0 && f->getGroupOutputGain(1) == 0);
    // the set gains are kept apart from the group gains
    CHECK(f->getInputGains()[0] == 1.0f / sqrtf(8.0f));
    Net::destroy(f);
  }

  // a chamber (0.4 s) into a hall (3 s), the input into the chamber, weakly
  // coupled: the chamber's energy falls at its own rate, and the total
  // stored energy, once the chamber has died away, at the hall's
  void testTwoSlopes(){
    typedef GroupedFDN<8, 2> Net;
    Net* f = Net::create(SR);
    f->setRampLength(0);
    f->setGroupT60(0, 0.4f);
    f->setGroupT60(1, 3.0f);
    f->setGroupInputGain(1, 0);
    f->setCoupling(0.04f);
    impulse(f, 2400);
    double c1 = stored(f, 0, 4);
    impulse(f, 9600, NULL, false);
    double c2 = stored(f, 0, 4);
    impulse(f, 36000, NULL, false);
    double e1 = stored(f);
    impulse(f, 48000, NULL, false);
    double e2 = stored(f);
    double early = 60 / (-10 * log10(c2 / c1) / (9600 / SR));
    double late = 60 / (-10 * log10(e2 / e1) / (48000 / SR));
    debugMessage("two slopes, early T60, late T60", (float)early, (float)late);
    CHECK(fabs(early / 0.4 - 1) < 0.03);
    CHECK(fabs(late / 3.0 - 1) < 0.03);
    // uncoupled, the hall stays silent
    f->reset();
    f->setCoupling(0);
    impulse(f, 9600);
    CHECK(stored(f, 4, 4) == 0);
    Net::destroy(f);
  }

  FDNCouplingTestPatch(){
    {
      TEST("grouped: coupling matrix");
      testCouplingMatrix<2>();
      testCouplingMatrix<4>();
      testCouplingMatrix<8>();
    }
    {
      TEST("grouped: lossless with coupling");
      testGroupedLossless<4, 2>();
      testGroupedLossless<8, 2>();
      testGroupedLossless<16, 4>();
    }
    {
      TEST("grouped: per-group T60s and gains");
      testGroups();
    }
    {
      TEST("grouped: two-slope decay");
      testTwoSlopes();
    }
  }
};
