#include "TestPatch.hpp"
#include "FDN.h"

/*
 * Unit test for FDN.h, at N = 4, 8 and 16:
 *
 *   defaults     the delays are pairwise co-prime, with no two different sets
 *                of up to 4 lines (2 at N = 16) of equal total delay
 *   lossless     an impulse's energy in the lines holds within 1e-4 dB over
 *                2 s (Hadamard, Householder, TVMatrix), 3e-3 dB with delays
 *                of 5-35 samples, shorter than a chunk
 *   decay        with one T60 everywhere, the stored energy falls by
 *                60 dB per T60 within 1%
 *   filters      line i's filter is designed for m_i samples: its gain at
 *                every band gives that band's T60 within 0.2%
 *   corrector    |T| times the make-up is sqrt(E(1 kHz) / E) within 0.05 dB
 *                at every band, E the loop's energy sum; within 0.5 dB of
 *                Jot's sqrt(T60(1 kHz) / T60) for long T60s; flat for equal
 *                T60s
 *   blocks       block size, in-place and mono vs stereo leave the output
 *                unchanged
 *   stable       20 s T60 with TVMatrix, 10 s of noise: finite and bounded
 */
class FDNTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr size_t BANDS = T60Filter::BANDS;

  struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed): s(seed) {}
    float uniform(float lo, float hi){
      s ^= s << 13;
      s ^= s >> 17;
      s ^= s << 5;
      return lo + (hi - lo) * (float)(s >> 8) / 16777216.0f;
    }
  };

  // energy in the lines: the last m_i samples of line i, the ones still to be read
  template<size_t N, class A>
  static double stored(FDN<N, A>* f){
    double e = 0;
    for(size_t i = 0; i < N; ++i){
      DelayLine<DELAY_INTEGER>* d = f->getDelayLine(i);
      const float* p = d->getData();
      size_t mask = d->getSize() - 1, w = d->getWriteIndex();
      for(int j = 1; j <= f->getDelay(i); ++j){
        double x = p[(w - j) & mask];
        e += x * x;
      }
    }
    return e;
  }

  // len samples in blocks of 32: a unit impulse first if kick, else silence
  template<size_t N, class A>
  static void impulse(FDN<N, A>* f, size_t len, float* out = NULL, bool kick = true){
    float x[32], y[32];
    for(size_t n = 0; n < len; n += 32){
      memset(x, 0, sizeof(x));
      if(n == 0 && kick)
        x[0] = 1;
      f->process(x, y, 32);
      if(out)
        memcpy(out + n, y, 32 * sizeof(float));
    }
  }

  static int gcd(int a, int b){
    while(b){
      int t = a % b;
      a = b;
      b = t;
    }
    return a;
  }

  // two different multisets of at most `order` delays with the same sum
  // (disjoint ones: a shared delay cancels to a lower order)
  static bool dependent(const int* m, size_t n, int order){
    const int maxSum = 4 * 4096;
    static int8_t used[4 * 4096 + 1][16];
    static bool seen[4 * 4096 + 1];
    memset(seen, 0, sizeof(seen));
    int8_t q[16];
    bool found = false;
    // enumerate non-decreasing index sequences of length 1..order
    for(int k = 1; k <= order && !found; ++k){
      int idx[4];
      for(int j = 0; j < k; ++j)
        idx[j] = 0;
      while(true){
        int sum = 0;
        memset(q, 0, sizeof(q));
        for(int j = 0; j < k; ++j){
          sum += m[idx[j]];
          q[idx[j]]++;
        }
        if(sum <= maxSum){
          if(seen[sum]){
            bool disjoint = true;
            for(size_t i = 0; i < n; ++i)
              disjoint = disjoint && !(q[i] && used[sum][i]);
            if(disjoint){
              found = true;
              break;
            }
          }else{
            seen[sum] = true;
            memcpy(used[sum], q, sizeof(q));
          }
        }
        int j = k - 1;
        while(j >= 0 && idx[j] == (int)n - 1)
          --j;
        if(j < 0)
          break;
        idx[j]++;
        for(int l = j + 1; l < k; ++l)
          idx[l] = idx[j];
      }
    }
    return found;
  }

  template<size_t N>
  void testDefaults(){
    const int* m = FDN<N>::getDefaultDelays();
    bool coprime = true;
    for(size_t i = 0; i < N; ++i)
      for(size_t j = i + 1; j < N; ++j)
        coprime = coprime && gcd(m[i], m[j]) == 1;
    CHECK(coprime);
    CHECK(!dependent(m, N, N == 16 ? 2 : 4));
    // the check can tell: 307 + 1021 = 557 + 771
    const int bad[] = {307, 557, 771, 1021};
    CHECK(dependent(bad, 4, 2));
  }

  template<size_t N>
  void testLossless(){
    for(int mode = 0; mode < 4; ++mode){
      FDN<N>* f = FDN<N>::create(SR);
      f->setLossless(true);
      if(mode == 1)
        f->setMatrix(MIXER_HOUSEHOLDER);
      if(mode == 2){
        f->setTimeVarying(true);
        f->getTVMatrix().setRate(1.0f);
        f->getTVMatrix().setDepth(1.0f);
      }
      if(mode == 3){
        // delays shorter than a chunk
        int d[N];
        for(size_t i = 0; i < N; ++i)
          d[i] = 5 + 2 * (int)i;
        f->setDelays(d);
      }
      impulse(f, 3200);
      double e0 = stored(f);
      impulse(f, (size_t)(2 * SR) - 3200, NULL, false);
      double drift = fabs(10 * log10(stored(f) / e0));
      debugMessage("lossless N, mode, drift dB", (float)N, (float)mode, (float)drift);
      CHECK(e0 > 0.1);
      // the short loops run 8000 passes in 2 s
      CHECK(drift < (mode == 3 ? 3e-3 : 1e-4));
      FDN<N>::destroy(f);
    }
  }

  template<size_t N>
  void testDecay(){
    FDN<N>* f = FDN<N>::create(SR);
    const float t60 = 0.5f;
    f->setRampLength(0);
    f->setT60(t60);
    impulse(f, 4800);
    double e1 = stored(f);
    impulse(f, 38400, NULL, false);
    double e2 = stored(f);
    double rate = -10 * log10(e2 / e1) / (38400 / SR); // dB per second
    double measured = 60 / rate;
    debugMessage("decay N, T60", (float)N, (float)measured);
    CHECK(fabs(measured / t60 - 1) < 0.01);
    FDN<N>::destroy(f);
  }

  template<size_t N>
  void testFilters(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    FDN<N>* f = FDN<N>::create(SR, t60);
    double worst = 0;
    for(size_t i = 0; i < N; ++i)
      for(size_t k = 0; k < BANDS; ++k){
        float g = f->getFilter(i)->getMagnitude(T60Filter::getBandFrequency(k));
        float achieved = T60Filter::t60(20 * log10f(g), (float)f->getDelay(i), SR);
        worst = max(worst, (double)fabsf(achieved / t60[k] - 1));
      }
    debugMessage("filters N, worst T60 error %", (float)N, (float)(worst * 100));
    CHECK(worst < 0.002);
    // new delays redesign the filters
    int d[N];
    for(size_t i = 0; i < N; ++i)
      d[i] = 2 * f->getDelay(i) + 1;
    FDN<N>* g = FDN<N>::create(SR, t60, 2 * 2909 + 1);
    g->setDelays(d);
    float m = g->getFilter(0)->getMagnitude(1000);
    CHECK_CLOSE(T60Filter::t60(20 * log10f(m), (float)d[0], SR), t60[5], 0.01f);
    FDN<N>::destroy(f);
    FDN<N>::destroy(g);
  }

  // the energy the loop returns at a band: mean of g^2 / (1 - g^2) over the lines
  template<size_t N, class A>
  static double energy(FDN<N, A>* f, float t60){
    double e = 0;
    for(size_t i = 0; i < N; ++i){
      double g2 = pow(10, -6.0 * f->getDelay(i) / (SR * t60));
      e += g2 / (1 - g2);
    }
    return e / N;
  }

  void testCorrector(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    FDN<8>* f = FDN<8>::create(SR, t60);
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

  template<size_t N>
  void testBlocks(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t n = 8192;
    float* x = new float[n];
    float* a = new float[n];
    float* b = new float[n];
    float* r = new float[n];
    Rng rng(N);
    for(size_t i = 0; i < n; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    FDN<N>* f = FDN<N>::create(SR, t60);
    FDN<N>* g = FDN<N>::create(SR, t60);
    f->getTVMatrix().setRate(2.0f);
    f->getTVMatrix().setDepth(0.5f);
    g->getTVMatrix().setRate(2.0f);
    g->getTVMatrix().setDepth(0.5f);
    f->setTimeVarying(true);
    g->setTimeVarying(true);
    f->process(x, a, n);
    for(size_t i = 0; i < n; i += 7)
      g->process(x + i, b + i, min((size_t)7, n - i));
    float diff = 0;
    for(size_t i = 0; i < n; ++i)
      diff = max(diff, fabsf(a[i] - b[i]));
    CHECK(diff < 1e-6f);
    // in place, and the stereo left output is the mono output
    f->reset();
    g->reset();
    memcpy(b, x, n * sizeof(float));
    g->process(b, b, n);
    f->process(x, a, r, n);
    diff = 0;
    float rl = 0, rr = 0;
    for(size_t i = 0; i < n; ++i){
      diff = max(diff, fabsf(a[i] - b[i]));
      rl += a[i] * a[i];
      rr += r[i] * r[i];
    }
    CHECK(diff < 1e-6f);
    CHECK(rr > 0.1f * rl);
    FDN<N>::destroy(f);
    FDN<N>::destroy(g);
    delete[] x;
    delete[] a;
    delete[] b;
    delete[] r;
  }

  template<size_t N>
  void testStable(){
    FDN<N>* f = FDN<N>::create(SR);
    f->setT60(20.0f);
    f->setTimeVarying(true);
    f->getTVMatrix().setRate(3.0f);
    f->getTVMatrix().setDepth(1.0f);
    float x[32], y[32];
    Rng rng(7);
    float peak = 0;
    bool finite = true;
    for(size_t n = 0; n < 10 * SR; n += 32){
      for(size_t i = 0; i < 32; ++i)
        x[i] = rng.uniform(-0.1f, 0.1f);
      f->process(x, y, 32);
      for(size_t i = 0; i < 32; ++i){
        finite = finite && isfinite(y[i]);
        peak = max(peak, fabsf(y[i]));
      }
    }
    debugMessage("stable N, peak", (float)N, peak);
    CHECK(finite);
    CHECK(peak < 20.0f);
    FDN<N>::destroy(f);
  }

  FDNTestPatch(){
    {
      TEST("default delays");
      testDefaults<4>();
      testDefaults<8>();
      testDefaults<16>();
    }
    {
      TEST("lossless mode keeps the energy");
      testLossless<4>();
      testLossless<8>();
      testLossless<16>();
    }
    {
      TEST("broadband decay rate");
      testDecay<4>();
      testDecay<8>();
      testDecay<16>();
    }
    {
      TEST("line filters designed for their delays");
      testFilters<4>();
      testFilters<8>();
      testFilters<16>();
    }
    {
      TEST("tone corrector");
      testCorrector();
    }
    {
      TEST("block size, in place, stereo");
      testBlocks<4>();
      testBlocks<8>();
      testBlocks<16>();
    }
    {
      TEST("long run stays bounded");
      testStable<4>();
      testStable<16>();
    }
    {
      TEST("lite designs build and decay");
      FDN<4, OnePoleT60Filter>* a = FDN<4, OnePoleT60Filter>::create(SR);
      FDN<8, ShelfT60Filter>* b = FDN<8, ShelfT60Filter>::create(SR);
      float y[4800];
      impulse(a, 4800, y);
      impulse(b, 4800, y);
      CHECK(stored(a) > 0 && stored(a) < 1);
      CHECK(stored(b) > 0 && stored(b) < 1);
      FDN<4, OnePoleT60Filter>::destroy(a);
      FDN<8, ShelfT60Filter>::destroy(b);
    }
  }
};
