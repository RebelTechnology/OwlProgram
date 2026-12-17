#include "TestPatch.hpp"
#include "FDN.h"
#include "FDNTestTools.h"

/*
 * Unit test for FDN.h's band split of the time-varying mode
 * (setCrossover(); FDNBandSplit.h), crossover 400 Hz:
 *
 *   lossless     lossless mode with the spin and the split on keeps an
 *                impulse's energy in the lines within 0.1 dB over 10
 *                minutes (FDN<8>, 1 rad at 1 Hz and pi at 4 Hz; the KB's
 *                bound is 0.5 dB), and within 0.05 dB over 20 s at N = 4,
 *                16, on a Householder and a dense matrix, and in groups
 *   sidebands    a 2 s T60 FDN<8> spinning at 1 rad, 2 Hz, fed a sine: the
 *                power off the sine's frequency, 3-4 s in, is under -40 dB
 *                at 50 Hz and -30 dB at 100 Hz with the split (-42 and -36
 *                measured; -5 and -0.4 without), and above -15 dB at 1 and
 *                4 kHz (-2.3 and -3.4)
 *   T60s         the octave T60s from 62 Hz to 8 kHz, from a sine's decay,
 *                spinning with the split, and still with it, within 5% of
 *                the static FDN's: the line filters make up the split's
 *                group delay
 *   off          setCrossover(0) after a crossover, and any crossover in
 *                the static mode, render as an FDN that never took one, to
 *                the bit; after reset(), two histories render the same, to
 *                the bit
 */
class FDNBandSplitTestPatch : public TestPatch, public FDNTestTools {
public:
  static constexpr float CROSSOVER = 400;

  // the stored energy's lowest and highest level over seconds, in dB from where it starts
  template<class F>
  static void energyRange(F* f, float seconds, double& lo, double& hi){
    impulse(f, 3200);
    const double e0 = stored(f);
    lo = hi = 0;
    const size_t blocks = (size_t)(seconds * SR / 32);
    for(size_t b = 0; b < blocks; b += 150){
      impulse(f, 150 * 32, NULL, false);
      const double d = 10 * log10(stored(f) / e0);
      lo = min(lo, d);
      hi = max(hi, d);
    }
  }

  template<class F>
  static void spin(F* f, float rate, float depth){
    f->setTimeVarying(true);
    for(size_t g = 0; g < F::GROUPS; ++g){
      f->getTVMatrix(g).setRate(rate);
      f->getTVMatrix(g).setDepth(depth);
    }
  }

  template<size_t N, size_t G>
  void testLossless(float seconds, float rate, float depth, int matrix, double bound){
    FDN<N, TwoStageT60Filter, G>* f = FDN<N, TwoStageT60Filter, G>::create(SR);
    f->setLossless(true);
    if(matrix == 1)
      f->setMatrix(MIXER_HOUSEHOLDER);
    if(matrix == 2){
      float m[(N / G) * (N / G)];
      randomOrthogonal<N / G>(m, 3);
      f->setMatrix(m);
    }
    if constexpr(G > 1)
      f->setCoupling(0.3f);
    spin(f, rate, depth);
    f->setCrossover(CROSSOVER);
    double lo, hi;
    energyRange(f, seconds, lo, hi);
    debugMessage("lossless split N G, lowest, highest dB", (float)(N * 100 + G), (float)lo, (float)hi);
    CHECK(lo > -bound && hi < bound);
    FDN<N, TwoStageT60Filter, G>::destroy(f);
  }

  // the power off hz, as a fraction of the output's in dB, 3 to 4 s into a sine
  static double offTone(FDN<8>* f, float hz){
    float x[32], y[32];
    double re = 0, im = 0, total = 0;
    const size_t from = 3 * (size_t)SR, to = 4 * (size_t)SR;
    for(size_t n = 0; n < to; n += 32){
      for(size_t i = 0; i < 32; ++i)
        x[i] = sinf(2 * (float)M_PI * hz * (float)((n + i) % (size_t)SR) / SR);
      f->process(x, y, 32);
      if(n >= from)
        for(size_t i = 0; i < 32; ++i){
          const double phase = 2 * M_PI * hz * (double)(n + i - from) / SR;
          re += y[i] * cos(phase);
          im += y[i] * sin(phase);
          total += (double)y[i] * y[i];
        }
    }
    const double tone = 2 * (re * re + im * im) / (double)(to - from);
    return 10 * log10(max(1 - tone / total, 1e-12));
  }

  static FDN<8>* spinning(const float* t60, bool split, float depth){
    FDN<8>* f = FDN<8>::create(SR, t60);
    spin(f, 2.0f, depth);
    if(split)
      f->setCrossover(CROSSOVER);
    return f;
  }

  void testSidebands(){
    float t60[BANDS];
    for(size_t k = 0; k < BANDS; ++k)
      t60[k] = 2.0f;
    const float hz[4] = {50, 100, 1000, 4000};
    const float below[2] = {-40, -30};
    for(size_t j = 0; j < 4; ++j){
      FDN<8>* a = spinning(t60, true, 1.0f);
      FDN<8>* b = spinning(t60, false, 1.0f);
      const double split = offTone(a, hz[j]), whole = offTone(b, hz[j]);
      debugMessage("sidebands Hz, split, whole band dB", hz[j], (float)split, (float)whole);
      if(j < 2){
        CHECK(split < below[j]);
        CHECK(whole > -15);
      }else{
        CHECK(split > -15);
      }
      FDN<8>::destroy(a);
      FDN<8>::destroy(b);
    }
  }

  // the T60 at hz from the decay of the stored energy, 0.1 to 0.6 s after 1 s of sine
  static double sineT60(FDN<8>* f, float hz){
    float x[32], y[32];
    for(size_t n = 0; n < (size_t)SR; n += 32){
      for(size_t i = 0; i < 32; ++i)
        x[i] = sinf(2 * (float)M_PI * hz * (float)(n + i) / SR);
      f->process(x, y, 32);
    }
    impulse(f, 4800, NULL, false);
    const double e1 = stored(f);
    impulse(f, 24000, NULL, false);
    const double e2 = stored(f);
    return 60 / (-10 * log10(e2 / e1) / (24000 / SR));
  }

  void testT60s(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    double worst = 0;
    for(size_t k = 1; k + 1 < BANDS; ++k){
      const float hz = T60Filter::getBandFrequency(k);
      FDN<8>* s = FDN<8>::create(SR, t60);
      FDN<8>* a = spinning(t60, true, 1.0f);
      FDN<8>* b = spinning(t60, true, 0.0f);
      const double ts = sineT60(s, hz), ta = sineT60(a, hz), tb = sineT60(b, hz);
      debugMessage("T60 Hz, spinning split / static, still split / static", hz, (float)(ta / ts), (float)(tb / ts));
      worst = max(worst, max(fabs(ta / ts - 1), fabs(tb / ts - 1)));
      FDN<8>::destroy(s);
      FDN<8>::destroy(a);
      FDN<8>::destroy(b);
    }
    debugMessage("T60 worst deviation from static %", (float)(100 * worst));
    CHECK(worst < 0.05);
  }

  template<size_t N>
  static bool sameRender(FDN<N>* a, FDN<N>* b, size_t len){
    float x[32], ya[32], yb[32];
    Rng rng(5);
    bool same = true;
    for(size_t n = 0; n < len; n += 32){
      for(size_t i = 0; i < 32; ++i)
        x[i] = rng.uniform(-1, 1);
      a->process(x, ya, 32);
      b->process(x, yb, 32);
      same = same && memcmp(ya, yb, sizeof(ya)) == 0;
    }
    return same;
  }

  template<size_t N>
  void testOff(){
    {
      // set and cleared before running, then cleared while running
      FDN<N>* a = FDN<N>::create(SR);
      FDN<N>* b = FDN<N>::create(SR);
      spin(a, 1.0f, 1.0f);
      spin(b, 1.0f, 1.0f);
      a->setCrossover(CROSSOVER);
      CHECK_EQUAL(a->getCrossover(), CROSSOVER);
      a->setCrossover(0);
      CHECK_EQUAL(a->getCrossover(), 0.0f);
      CHECK(sameRender(a, b, 9600));
      FDN<N>::destroy(a);
      FDN<N>::destroy(b);
    }
    {
      // the static mode ignores it
      FDN<N>* a = FDN<N>::create(SR);
      FDN<N>* b = FDN<N>::create(SR);
      a->setCrossover(CROSSOVER);
      CHECK(sameRender(a, b, 9600));
      a->setCrossover(SR);
      CHECK_EQUAL(a->getCrossover(), 0.45f * SR);
      FDN<N>::destroy(a);
      FDN<N>::destroy(b);
    }
    {
      // reset() restarts the split, its allpasses and angles, whatever ran before
      FDN<N>* a = FDN<N>::create(SR);
      FDN<N>* b = FDN<N>::create(SR);
      spin(a, 3.0f, 1.0f);
      spin(b, 3.0f, 1.0f);
      a->setCrossover(CROSSOVER);
      b->setCrossover(CROSSOVER);
      impulse(a, 4800);
      impulse(b, 9632);
      a->reset();
      b->reset();
      CHECK(sameRender(a, b, 9600));
      FDN<N>::destroy(a);
      FDN<N>::destroy(b);
    }
  }

  FDNBandSplitTestPatch(){
    {
      TEST("band split: lossless energy held over 10 minutes");
      testLossless<8, 1>(600, 1.0f, 1.0f, 0, 0.1);
      testLossless<8, 1>(600, 4.0f, (float)M_PI, 0, 0.1);
    }
    {
      TEST("band split: lossless at N 4, 16, other matrices, groups");
      testLossless<4, 1>(20, 1.0f, 1.0f, 0, 0.05);
      testLossless<16, 1>(20, 1.0f, 1.0f, 0, 0.05);
      testLossless<8, 1>(20, 2.0f, 1.0f, 1, 0.05);
      testLossless<8, 1>(20, 2.0f, 1.0f, 2, 0.05);
      testLossless<16, 2>(20, 1.0f, 1.0f, 0, 0.05);
    }
    {
      TEST("band split: a low sine gains no sidebands, a high one does");
      testSidebands();
    }
    {
      TEST("band split: band T60s unchanged with the spin on");
      testT60s();
    }
    {
      TEST("band split: off renders as before");
      testOff<4>();
      testOff<8>();
      testOff<16>();
    }
  }
};
