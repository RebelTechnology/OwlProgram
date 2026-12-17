#include "TestPatch.hpp"
#include "FDN.h"
#include "Freeze.h"

/*
 * Unit test for FDN's hold gains (processHeld) and decay scale
 * (setDecayScale), at N = 4, 8 and 16:
 *
 *   hold 0       a hold of 0 everywhere, or NULL, renders as process(), to
 *                the bit (FDN, ModulatedFDN, GroupedFDN, mono and stereo)
 *   hold 1       a hold of 1 everywhere renders as lossless mode, to the
 *                bit, whatever the decay scale
 *   blocks       block size leaves a held render unchanged
 *   bounded      a Freeze (FREEZE_MODE_FREEZE, 0.2 s) engaged on a tail:
 *                the stored energy never rises over its value at the
 *                engage by more than 0.5 dB, holds within 0.03 dB over
 *                10 s once frozen, and after the release falls by 60 dB
 *                per T60 within 2%
 *   decay scale  at one T60 everywhere, a scale k decays in k T60 within
 *                1% (each group at its own in a GroupedFDN); k = 1 after a
 *                reset renders as an FDN that never had one, to the bit
 */
class FDNFreezeTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr size_t BANDS = T60Filter::BANDS;

  struct Noise {
    uint32_t state = 12345;
    float next(){
      state = state * 1664525u + 1013904223u;
      return (float)(int32_t)state * (1.0f / 2147483648.0f);
    }
  };

  template<class F>
  static double stored(F* f, size_t first, size_t count){
    double e = 0;
    for(size_t i = first; i < first + count; ++i){
      DelayLine<NO_INTERPOLATION>* d = f->getDelayLine(i);
      const float* p = d->getData();
      size_t mask = d->getSize() - 1, w = d->getWriteIndex();
      for(int j = 1; j <= f->getDelay(i); ++j){
        double x = p[(w - j) & mask];
        e += x * x;
      }
    }
    return e;
  }

  /** 0.2 s of noise, then silence: sample n of the test input */
  static float input(size_t n, Noise& noise){
    return n < 9600 ? 0.5f * noise.next() : 0.0f;
  }

  static const float* hall(){
    static const float t[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    return t;
  }

  /**
   * len samples of the test input through f in blocks of block, into left
   * and right (right NULL: mono); held with hold gains s if mode is 1, a
   * NULL hold if 2, else process()
   */
  template<class F>
  static void render(F* f, float* left, float* right, size_t len, size_t block, int mode, const float* s){
    Noise noise;
    float x[256];
    for(size_t n = 0; n < len; n += block){
      const size_t k = min(block, len - n);
      for(size_t j = 0; j < k; ++j)
        x[j] = input(n + j, noise);
      if(mode == 0){
        if(right)
          f->process(x, left + n, right + n, k);
        else
          f->process(x, left + n, k);
      }else{
        const float* h = mode == 1 ? s + n : NULL;
        if(right)
          f->processHeld(x, left + n, right + n, h, k);
        else
          f->processHeld(x, left + n, h, k);
      }
    }
  }

  template<class F>
  static void setup(F* f){
    f->setRampLength(0);
    f->setT60(hall());
  }

  /** A hold of 0, or NULL, renders as process() */
  template<class F, bool modulated = false>
  void testHoldZero(){
    const size_t len = 48000;
    float* a = new float[len];
    float* b = new float[len];
    float* c = new float[len];
    float* d = new float[len];
    float* s = new float[len];
    for(size_t n = 0; n < len; ++n)
      s[n] = 0;
    for(int stereo = 0; stereo < 2; ++stereo){
      F* f = F::create(SR);
      F* g = F::create(SR);
      F* h = F::create(SR);
      setup(f);
      setup(g);
      setup(h);
      if constexpr(F::GROUPS > 1){
        f->setCoupling(0.3f);
        g->setCoupling(0.3f);
        h->setCoupling(0.3f);
      }
      if constexpr(modulated){
        f->setModulation(14.4f, 2.5f);
        g->setModulation(14.4f, 2.5f);
        h->setModulation(14.4f, 2.5f);
      }
      render(f, a, stereo ? b : NULL, len, 32, 0, s);
      render(g, c, stereo ? d : NULL, len, 32, 1, s);
      CHECK(memcmp(a, c, len * sizeof(float)) == 0);
      if(stereo){
        CHECK(memcmp(b, d, len * sizeof(float)) == 0);
      }
      render(h, c, stereo ? d : NULL, len, 32, 2, s);
      CHECK(memcmp(a, c, len * sizeof(float)) == 0);
      if(stereo){
        CHECK(memcmp(b, d, len * sizeof(float)) == 0);
      }
      F::destroy(f);
      F::destroy(g);
      F::destroy(h);
    }
    delete[] a;
    delete[] b;
    delete[] c;
    delete[] d;
    delete[] s;
  }

  /** A hold of 1 renders as lossless mode, whatever the decay scale */
  template<class F, bool modulated = false>
  void testHoldOne(float scale){
    const size_t len = 48000;
    float* a = new float[len];
    float* b = new float[len];
    float* c = new float[len];
    float* d = new float[len];
    float* s = new float[len];
    for(size_t n = 0; n < len; ++n)
      s[n] = 1;
    F* f = F::create(SR);
    F* g = F::create(SR);
    setup(f);
    setup(g);
    if constexpr(modulated){
      f->setModulation(14.4f, 2.5f);
      g->setModulation(14.4f, 2.5f);
    }
    f->setLossless(true);
    g->setDecayScale(scale);
    render(f, a, b, len, 32, 0, s);
    render(g, c, d, len, 32, 1, s);
    CHECK(memcmp(a, c, len * sizeof(float)) == 0);
    CHECK(memcmp(b, d, len * sizeof(float)) == 0);
    constexpr size_t N = F::GROUPS * F::GROUP_SIZE;
    CHECK(stored(f, 0, N) == stored(g, 0, N));
    F::destroy(f);
    F::destroy(g);
    delete[] a;
    delete[] b;
    delete[] c;
    delete[] d;
    delete[] s;
  }

  /** Block sizes 32, 7 and 160 give one held render */
  template<size_t N>
  void testBlocks(){
    const size_t len = 48000;
    float* ref[2] = {new float[len], new float[len]};
    float* out[2] = {new float[len], new float[len]};
    float* s = new float[len];
    Freeze fz(4800);
    float c[1];
    for(size_t n = 0; n < len; ++n){
      if(n == 4800)
        fz.setFrozen(true);
      if(n == 24000)
        fz.setFrozen(false);
      fz.getHoldGains(c, s + n, 1);
    }
    const size_t blocks[] = {32, 7, 160};
    for(size_t k = 0; k < 3; ++k){
      FDN<N>* f = FDN<N>::create(SR);
      setup(f);
      f->setDecayScale(0.7f);
      render(f, k ? out[0] : ref[0], k ? out[1] : ref[1], len, blocks[k], 1, s);
      if(k){
        CHECK(memcmp(ref[0], out[0], len * sizeof(float)) == 0);
        CHECK(memcmp(ref[1], out[1], len * sizeof(float)) == 0);
      }
      FDN<N>::destroy(f);
    }
    for(size_t ch = 0; ch < 2; ++ch){
      delete[] ref[ch];
      delete[] out[ch];
    }
    delete[] s;
  }

  /**
   * A Freeze engaged at the end of the input's 0.2 s, over 0.2 s, held 10 s,
   * released over 0.2 s, at one T60 of 1 s everywhere
   */
  template<size_t N>
  void testBounded(){
    FDN<N>* f = FDN<N>::create(SR);
    f->setRampLength(0);
    f->setT60(1.0f);
    Freeze fz(9600);
    fz.setMode(FREEZE_MODE_FREEZE);
    Noise noise;
    float x[32], c[32], s[32], l[32], r[32];
    const size_t engage = 9600, frozen = engage + 9600, release = frozen + 480000;
    const size_t released = release + 9600, end = released + 48000;
    double e0 = 0, eFrozen = 0, eHeld = 0, eReleased = 0, worst = 0, peak = 0;
    for(size_t n = 0; n < end; n += 32){
      if(n == engage){
        fz.setFrozen(true);
        e0 = stored(f, 0, N);
      }
      if(n == release)
        fz.setFrozen(false);
      fz.getHoldGains(c, s, 32);
      for(size_t j = 0; j < 32; ++j)
        x[j] = c[j] * input(n + j, noise);
      f->processHeld(x, l, r, s, 32);
      const double e = stored(f, 0, N);
      if(n >= engage && n < release)
        worst = max(worst, e / e0);
      for(size_t j = 0; j < 32; ++j)
        peak = max(peak, (double)max(fabsf(l[j]), fabsf(r[j])));
      if(n + 32 == frozen)
        eFrozen = e;
      if(n + 32 == release)
        eHeld = e;
      if(n + 32 == released)
        eReleased = e;
    }
    const double eEnd = stored(f, 0, N);
    const double rise = 10 * log10(worst);
    const double drift = fabs(10 * log10(eHeld / eFrozen));
    const double t60 = 60 / (-10 * log10(eEnd / eReleased) / ((end - released) / SR));
    debugMessage("bounded rise, drift dB", (float)rise, (float)drift);
    debugMessage("released T60", (float)t60);
    CHECK(rise < 0.5);
    CHECK(drift < 0.03);
    CHECK(fabs(t60 - 1) < 0.02);
    CHECK(peak < 2);
    CHECK(eFrozen > 1e-3 * e0);
    FDN<N>::destroy(f);
  }

  /** Stored energy decay of lines first .. first + count - 1 over 0.4 s, after 0.1 s of an impulse, as a T60 */
  template<class F>
  static double decayT60(F* f, size_t first, size_t count, double& other, size_t ofirst, size_t ocount){
    float x[32] = {}, y[32];
    x[0] = 1;
    f->process(x, y, 32);
    x[0] = 0;
    for(size_t n = 32; n < 4800; n += 32)
      f->process(x, y, 32);
    const double e1 = stored(f, first, count), o1 = ocount ? stored(f, ofirst, ocount) : 1;
    for(size_t n = 0; n < 19200; n += 32)
      f->process(x, y, 32);
    const double e2 = stored(f, first, count), o2 = ocount ? stored(f, ofirst, ocount) : 1;
    other = ocount ? 60 / (-10 * log10(o2 / o1) / (19200 / SR)) : 0;
    return 60 / (-10 * log10(e2 / e1) / (19200 / SR));
  }

  template<size_t N>
  void testDecayScale(){
    const float scales[] = {1.0f, 0.5f, 0.2f};
    for(float k : scales){
      FDN<N>* f = FDN<N>::create(SR);
      f->setRampLength(0);
      f->setT60(1.0f);
      f->setDecayScale(k);
      double unused;
      const double t = decayT60(f, 0, N, unused, 0, 0);
      debugMessage("decay scale, T60", k, (float)t);
      CHECK(fabs(t / k - 1) < 0.01);
      FDN<N>::destroy(f);
    }
    // a scale of 1 again, after a reset, is an FDN that never had one
    FDN<N>* f = FDN<N>::create(SR);
    FDN<N>* g = FDN<N>::create(SR);
    setup(f);
    setup(g);
    f->setDecayScale(0.3f);
    const size_t len = 24000;
    float* a = new float[len];
    float* b = new float[len];
    float* s = NULL;
    render(f, a, NULL, len, 32, 0, s);
    f->setDecayScale(1.0f);
    CHECK(f->getDecayScale() == 1.0f);
    f->reset();
    render(f, a, NULL, len, 32, 0, s);
    render(g, b, NULL, len, 32, 0, s);
    CHECK(memcmp(a, b, len * sizeof(float)) == 0);
    FDN<N>::destroy(f);
    FDN<N>::destroy(g);
    delete[] a;
    delete[] b;
  }

  /** Two uncoupled groups at 0.5 and 2 s: a scale of 0.5 halves each */
  void testGroupedDecayScale(){
    GroupedFDN<8, 2>* f = GroupedFDN<8, 2>::create(SR);
    f->setRampLength(0);
    f->setGroupT60(0, 0.5f);
    f->setGroupT60(1, 2.0f);
    f->setDecayScale(0.5f);
    double t1;
    const double t0 = decayT60(f, 0, 4, t1, 4, 4);
    debugMessage("grouped decay scale, T60s", (float)t0, (float)t1);
    CHECK(fabs(t0 / 0.25 - 1) < 0.01);
    CHECK(fabs(t1 / 1.0 - 1) < 0.01);
    GroupedFDN<8, 2>::destroy(f);
  }

  FDNFreezeTestPatch(){
    {
      TEST("hold 0 renders as process()");
      testHoldZero<FDN<4>>();
      testHoldZero<FDN<8>>();
      testHoldZero<FDN<16>>();
      testHoldZero<ModulatedFDN<8>, true>();
      testHoldZero<GroupedFDN<8, 2>>();
      testHoldZero<FDN<8, ShelfT60Filter>>();
    }
    {
      TEST("hold 1 renders as lossless mode");
      testHoldOne<FDN<4>>(1.0f);
      testHoldOne<FDN<8>>(0.5f);
      testHoldOne<FDN<16>>(1.0f);
      testHoldOne<ModulatedFDN<8>, true>(0.5f);
      testHoldOne<GroupedFDN<8, 2>>(1.0f);
      testHoldOne<FDN<8, ShelfT60Filter>>(0.5f);
    }
    {
      TEST("held render: block size");
      testBlocks<8>();
    }
    {
      TEST("freeze engage and release bounded");
      testBounded<4>();
      testBounded<8>();
      testBounded<16>();
    }
    {
      TEST("decay scale");
      testDecayScale<4>();
      testDecayScale<8>();
      testDecayScale<16>();
      testGroupedDecayScale();
    }
  }
};
