#include "TestPatch.hpp"
#include "FDN.h"

/*
 * Unit test for VelvetMatrix.h and FDN<N>'s velvet feedback matrix option:
 *
 *   pulses       every entry of the M x M FIR matrix, M = 4, 8, 16 and
 *                K = 1, 2, 3 stages, after a Hadamard (V(z) H, as in an FDN),
 *                holds M^K pulses of magnitude M^(-(K + 1)/2),
 *                one per grid cell of 1 / density samples, within
 *                getSpread(); the paths' mean delay is getMeanDelay()
 *   paraunitary  sum_t A(t)^T A(t + lag) is I at lag 0 and 0 at every
 *                other lag, within 1e-6
 *   blocks       block sizes 1, 7, 32 give the same output
 *   reference    process() on noise, in blocks of 1 to 32 frames that wrap
 *                every ring at every offset, matches a per-sample delay
 *                line and Mixer::hadamard() per frame within 1e-6 of the
 *                peak, M = 2, 4, 8, 16 and K = 1, 2, 3
 *   lossless     a lossless FDN<N> with the stages (Hadamard, Householder,
 *                TVMatrix; K = 1-3; delays of 5-35 samples) and a coupled
 *                GroupedFDN keep an impulse's energy, in the lines and the
 *                stage delays, within 1e-4 dB over 2 s (3e-3 dB for the
 *                short lines)
 *   bounded      20 s T60 with TVMatrix and 10 s of noise, the stages on,
 *                with modulated reads and through delay fades: finite and
 *                bounded as without them
 *   design       the line filters are designed for m_i plus the mean
 *                delay; one T60 everywhere decays at it within 3%
 *   density      in the first 100 ms of an impulse response (50 ms at N = 16)
 *                the stages give over 4 times the scalar matrix's samples
 *                above -80 dB
 *   off          setVelvetMatrix(0) gives the FDN's render back, to the bit
 */
class VelvetMatrixTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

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

  // energy in the lines (the last m_i samples) and in the velvet stages
  template<size_t N, class A, size_t G, bool Mod>
  static double stored(FDN<N, A, G, Mod>* f){
    double e = 0;
    for(size_t i = 0; i < N; ++i){
      DelayLine<NO_INTERPOLATION>* d = f->getDelayLine(i);
      const float* p = d->getData();
      size_t mask = d->getSize() - 1, w = d->getWriteIndex();
      for(int j = 1; j <= f->getDelay(i); ++j){
        double x = p[(w - j) & mask];
        e += x * x;
      }
    }
    for(size_t g = 0; g < G; ++g)
      if(f->getVelvetMatrix(g))
        e += f->getVelvetMatrix(g)->getStoredEnergy();
    return e;
  }

  template<size_t N, class A, size_t G, bool Mod>
  static void impulse(FDN<N, A, G, Mod>* f, size_t len, float* out = NULL, bool kick = true){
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

  // the FIR matrix of V(z) H: h[(i * M + j) * L + t], output i from a unit impulse into input j
  template<size_t M>
  static float* response(VelvetMatrix<M>* v, size_t L, size_t block = 32){
    float* h = new float[M * M * L];
    float buf[M][32];
    float* x[M];
    for(size_t c = 0; c < M; ++c)
      x[c] = buf[c];
    for(size_t j = 0; j < M; ++j){
      // through the Hadamard an FDN's matrix would be: V(z) H
      float u[M] = {};
      u[j] = 1;
      Mixer<M>::hadamard(u);
      v->clear();
      for(size_t t = 0; t < L; t += block){
        const size_t len = min(block, L - t);
        for(size_t c = 0; c < M; ++c)
          for(size_t n = 0; n < len; ++n)
            buf[c][n] = t + n == 0 ? u[c] : 0.0f;
        v->process(x, len);
        for(size_t i = 0; i < M; ++i)
          for(size_t n = 0; n < len; ++n)
            h[(i * M + j) * L + t + n] = buf[i][n];
      }
    }
    return h;
  }

  template<size_t M>
  void testMatrix(size_t K){
    const float density = 1.0f / 8;
    VelvetMatrix<M>* v = VelvetMatrix<M>::create(K, density, 3);
    CHECK_EQUAL(v->getStages(), K);
    const size_t L = (size_t)v->getSpread() + 64;
    float* h = response(v, L);
    size_t pulses = 1;
    for(size_t k = 0; k < K; ++k)
      pulses *= M;
    const float mag = 1.0f / sqrtf((float)(pulses * M));
    bool counts = true, magnitudes = true, cells = true, within = true;
    double delaySum = 0;
    const size_t cellCount = (size_t)(v->getSpread() * density) + 2;
    bool* used = new bool[cellCount];
    for(size_t e = 0; e < M * M; ++e){
      const float* p = h + e * L;
      size_t count = 0;
      memset(used, 0, cellCount);
      for(size_t t = 0; t < L; ++t){
        if(fabsf(p[t]) < 1e-6f)
          continue;
        ++count;
        magnitudes = magnitudes && fabsf(fabsf(p[t]) - mag) < 1e-5f;
        within = within && t <= (size_t)v->getSpread();
        const size_t cell = (size_t)(t * density);
        cells = cells && cell < cellCount && !used[cell];
        if(cell < cellCount)
          used[cell] = true;
        delaySum += t * (double)p[t] * p[t];
      }
      counts = counts && count == pulses;
    }
    delete[] used;
    CHECK(counts);
    CHECK(magnitudes);
    CHECK(cells);
    CHECK(within);
    // every entry's energy is 1 / M: the energy-weighted mean delay over the entries
    CHECK_CLOSE((float)(delaySum / M), v->getMeanDelay(), 0.01f * v->getMeanDelay() + 0.01f);
    // paraunitary: the columns' correlations at every lag, over the pulses
    int* at = new int[M * M * pulses];
    float* val = new float[M * M * pulses];
    if(!counts)
      return;
    for(size_t e = 0; e < M * M; ++e){
      size_t k = 0;
      for(size_t t = 0; t < L && k < pulses; ++t)
        if(fabsf(h[e * L + t]) >= 1e-6f){
          at[e * pulses + k] = (int)t;
          val[e * pulses + k++] = h[e * L + t];
        }
    }
    double* corr = new double[2 * L];
    float worst = 0;
    for(size_t a = 0; a < M; ++a)
      for(size_t b = a; b < M; ++b){
        memset(corr, 0, 2 * L * sizeof(double));
        for(size_t i = 0; i < M; ++i){
          const size_t ea = (i * M + a) * pulses, eb = (i * M + b) * pulses;
          for(size_t p = 0; p < pulses; ++p)
            for(size_t q = 0; q < pulses; ++q)
              corr[L + at[eb + q] - at[ea + p]] += (double)val[ea + p] * val[eb + q];
        }
        for(size_t lag = 0; lag < 2 * L; ++lag){
          const double want = a == b && lag == L ? 1 : 0;
          worst = max(worst, (float)fabs(corr[lag] - want));
        }
      }
    delete[] at;
    delete[] val;
    delete[] corr;
    debugMessage("velvet M, K, paraunitary error", (float)M, (float)K, worst);
    CHECK(worst < 1e-6f);
    // block size leaves the response unchanged
    float* h1 = response(v, L, 1);
    float* h7 = response(v, L, 7);
    float diff = 0;
    for(size_t n = 0; n < M * M * L; ++n)
      diff = max(diff, max(fabsf(h[n] - h1[n]), fabsf(h[n] - h7[n])));
    CHECK(diff == 0);
    delete[] h;
    delete[] h1;
    delete[] h7;
    VelvetMatrix<M>::destroy(v);
  }

  // process() against a per-sample reference built from getDelay(): each
  // stage a delay line per channel, then Mixer<M>::hadamard() per frame;
  // noise in, blocks of 1 to CHUNK frames in a cycle of 169 frames, odd
  // and so prime to the rings' power-of-two sizes: the chunks wrap every
  // ring at every offset; returns the largest difference over the peak
  template<size_t M>
  static float referenceError(size_t K, uint32_t seed){
    VelvetMatrix<M>* v = VelvetMatrix<M>::create(K, 1.0f / 8, seed);
    // a power of two above every delay, past which the chunks wrap every ring twice
    size_t RING = 64;
    while(RING < (size_t)v->getSpread() + 64)
      RING <<= 1;
    float* lines = new float[K * M * RING]();
    float buf[M][32];
    float* x[M];
    for(size_t c = 0; c < M; ++c)
      x[c] = buf[c];
    static const size_t blocks[] = {32, 1, 7, 31, 13, 32, 5, 29, 2, 17};
    Rng rng(seed + 11);
    size_t t = 0;
    float worst = 0, peak = 0;
    for(size_t b = 0; t < 2 * RING + 1000; ++b){
      const size_t len = blocks[b % 10];
      float ref[M][32];
      for(size_t c = 0; c < M; ++c)
        for(size_t n = 0; n < len; ++n)
          ref[c][n] = buf[c][n] = rng.uniform(-1, 1);
      v->process(x, len);
      for(size_t n = 0; n < len; ++n){
        float f[M];
        for(size_t c = 0; c < M; ++c)
          f[c] = ref[c][n];
        for(size_t k = 0; k < K; ++k){
          for(size_t c = 0; c < M; ++c){
            float* line = lines + (k * M + c) * RING;
            line[(t + n) % RING] = f[c];
            f[c] = line[(t + n + RING - (size_t)v->getDelay(k, c)) % RING];
          }
          Mixer<M>::hadamard(f);
        }
        for(size_t c = 0; c < M; ++c){
          worst = max(worst, fabsf(buf[c][n] - f[c]));
          peak = max(peak, fabsf(f[c]));
        }
      }
      t += len;
    }
    delete[] lines;
    VelvetMatrix<M>::destroy(v);
    return worst / peak;
  }
  template<size_t M>
  void testReference(){
    for(size_t k = 1; k <= VelvetMatrix<M>::MAX_STAGES; ++k){
      const float e = referenceError<M>(k, 5);
      debugMessage("velvet M, K, error against the per-sample reference", (float)M, (float)k, e);
      CHECK(e <= 1e-6f);
    }
  }

  template<size_t N>
  void testLossless(){
    for(int mode = 0; mode < 5; ++mode){
      FDN<N>* f = FDN<N>::create(SR);
      f->setLossless(true);
      f->setVelvetMatrix(mode == 3 ? 3 : mode == 4 ? 1 : 2, 1.0f / 8, N);
      if(mode == 1)
        f->setMatrix(MIXER_HOUSEHOLDER);
      if(mode == 2){
        f->setTimeVarying(true);
        f->getTVMatrix().setRate(1.0f);
        f->getTVMatrix().setDepth(1.0f);
      }
      if(mode == 4){
        int d[N];
        for(size_t i = 0; i < N; ++i)
          d[i] = 5 + 2 * (int)i;
        f->setDelays(d);
      }
      impulse(f, 3200);
      double e0 = stored(f);
      impulse(f, (size_t)(2 * SR) - 3200, NULL, false);
      double drift = fabs(10 * log10(stored(f) / e0));
      debugMessage("velvet lossless N, mode, drift dB", (float)N, (float)mode, (float)drift);
      CHECK(e0 > 0.1);
      CHECK(drift < (mode == 4 ? 3e-3 : 1e-4));
      FDN<N>::destroy(f);
    }
  }

  void testGroupedLossless(){
    GroupedFDN<8, 2>* f = GroupedFDN<8, 2>::create(SR);
    f->setLossless(true);
    f->setCoupling(0.3f);
    f->setVelvetMatrix(2, 1.0f / 8);
    CHECK(f->getVelvetMatrix(0) != NULL && f->getVelvetMatrix(1) != NULL);
    CHECK(f->getVelvetMatrix(0)->getDelay(1, 1) != f->getVelvetMatrix(1)->getDelay(1, 1) ||
          f->getVelvetMatrix(0)->getDelay(0, 1) != f->getVelvetMatrix(1)->getDelay(0, 1));
    impulse(f, 3200);
    double e0 = stored(f);
    impulse(f, (size_t)(2 * SR) - 3200, NULL, false);
    double drift = fabs(10 * log10(stored(f) / e0));
    debugMessage("velvet grouped lossless drift dB", (float)drift);
    CHECK(drift < 1e-4);
    GroupedFDN<8, 2>::destroy(f);
  }

  // 10 s of noise into 20 s T60s with a turning TVMatrix: finite, bounded
  template<class F>
  static float noisePeak(F* f, bool fades){
    float x[32], y[32];
    Rng rng(7);
    float peak = 0;
    int d[16];
    int size = 0;
    for(size_t n = 0; n < 10 * SR; n += 32){
      if(fades && !f->isFading()){
        size ^= 1;
        for(size_t i = 0; i < 16; ++i)
          d[i] = FDNDelays<16>::getDefaultDelays()[i] * (size ? 5 : 4) / 4;
        f->setDelays(d);
      }
      for(size_t i = 0; i < 32; ++i)
        x[i] = rng.uniform(-0.1f, 0.1f);
      f->process(x, y, 32);
      for(size_t i = 0; i < 32; ++i)
        peak = isfinite(y[i]) ? max(peak, fabsf(y[i])) : INFINITY;
    }
    return peak;
  }

  void testBounded(){
    for(int mode = 0; mode < 3; ++mode){
      ModulatedFDN<16>* plain = ModulatedFDN<16>::create(SR, NULL, 2600);
      ModulatedFDN<16>* f = ModulatedFDN<16>::create(SR, NULL, 2600);
      ModulatedFDN<16>* all[2] = {plain, f};
      f->setVelvetMatrix(2);
      for(ModulatedFDN<16>* g : all){
        g->setT60(20.0f);
        g->setTimeVarying(true);
        g->getTVMatrix().setRate(3.0f);
        g->getTVMatrix().setDepth(1.0f);
        if(mode == 1)
          g->setModulation(0.0003f * SR, 2.5f);
      }
      const float a = noisePeak(plain, mode == 2);
      const float b = noisePeak(f, mode == 2);
      debugMessage("velvet bounded mode, peak without, with", (float)mode, a, b);
      CHECK(isfinite(b));
      CHECK(b < 20.0f);
      ModulatedFDN<16>::destroy(plain);
      ModulatedFDN<16>::destroy(f);
    }
  }

  template<size_t N>
  void testDesign(){
    FDN<N>* f = FDN<N>::create(SR);
    const float t60 = 0.5f;
    f->setRampLength(0);
    f->setT60(t60);
    f->setVelvetMatrix(N == 16 ? 1 : 2, 1.0f / 8, 1);
    const float mean = f->getVelvetMatrix()->getMeanDelay();
    CHECK(mean > 0);
    float worst = 0;
    for(size_t i = 0; i < N; ++i){
      const float m = f->getFilter(i)->getMagnitude(1000);
      const float got = T60Filter::t60(20 * log10f(m), (float)f->getDelay(i) + mean, SR);
      worst = max(worst, fabsf(got / t60 - 1));
    }
    CHECK(worst < 0.002f);
    impulse(f, 4800);
    double e1 = stored(f);
    impulse(f, 38400, NULL, false);
    double e2 = stored(f);
    double measured = 60 / (-10 * log10(e2 / e1) / (38400 / SR));
    debugMessage("velvet decay N, mean delay, T60", (float)N, mean, (float)measured);
    CHECK(fabs(measured / t60 - 1) < 0.03);
    FDN<N>::destroy(f);
  }

  template<size_t N>
  void testDensity(){
    // N = 16's scalar matrix fills the second pass already
    const size_t len = N == 16 ? 2400 : 4800;
    float* a = new float[len];
    float* b = new float[len];
    FDN<N>* f = FDN<N>::create(SR);
    FDN<N>* g = FDN<N>::create(SR);
    g->setVelvetMatrix(N == 16 ? 1 : 2, 1.0f / 8);
    impulse(f, len, a);
    impulse(g, len, b);
    size_t na = 0, nb = 0;
    for(size_t n = 0; n < len; ++n){
      na += fabsf(a[n]) > 1e-4f;
      nb += fabsf(b[n]) > 1e-4f;
    }
    debugMessage("velvet density N, scalar, velvet", (float)N, (float)na, (float)nb);
    CHECK(nb > 4 * na);
    FDN<N>::destroy(f);
    FDN<N>::destroy(g);
    delete[] a;
    delete[] b;
  }

  template<size_t N>
  void testOff(){
    const size_t len = 9600;
    float* a = new float[len];
    float* b = new float[len];
    float* c = new float[len];
    FDN<N>* f = FDN<N>::create(SR);
    FDN<N>* g = FDN<N>::create(SR);
    g->setRampLength(0);
    impulse(f, len, a);
    g->setVelvetMatrix(2);
    impulse(g, len, c);
    g->setVelvetMatrix(0);
    CHECK(g->getVelvetMatrix() == NULL);
    g->reset();
    impulse(g, len, b);
    bool same = memcmp(a, b, len * sizeof(float)) == 0;
    bool differs = memcmp(a, c, len * sizeof(float)) != 0;
    CHECK(same);
    CHECK(differs);
    FDN<N>::destroy(f);
    FDN<N>::destroy(g);
    delete[] a;
    delete[] b;
    delete[] c;
  }

  VelvetMatrixTestPatch(){
    {
      TEST("velvet matrix: pulses, paraunitary, blocks");
      for(size_t k = 1; k <= 3; ++k){
        testMatrix<4>(k);
        testMatrix<8>(k);
      }
      testMatrix<16>(1);
      testMatrix<16>(2);
    }
    {
      TEST("velvet matrix: block process() against the per-sample reference");
      testReference<2>();
      testReference<4>();
      testReference<8>();
      testReference<16>();
    }
    {
      TEST("velvet FDN: lossless");
      testLossless<4>();
      testLossless<8>();
      testLossless<16>();
      testGroupedLossless();
    }
    {
      TEST("velvet FDN: bounded");
      testBounded();
    }
    {
      TEST("velvet FDN: design and decay");
      testDesign<4>();
      testDesign<8>();
      testDesign<16>();
    }
    {
      TEST("velvet FDN: echo density");
      testDensity<4>();
      testDensity<8>();
      testDensity<16>();
    }
    {
      TEST("velvet FDN: off renders as before");
      testOff<4>();
      testOff<8>();
      testOff<16>();
    }
  }
};
