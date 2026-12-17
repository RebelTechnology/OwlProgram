#include "TestPatch.hpp"
#include "FDN.h"
#include "FDNTestTools.h"

/*
 * Unit test for FDN.h's FDN<N>, at N = 4, 8 and 16:
 *
 *   fade         a delay change on a sine crossfades with at most 1.5 times
 *                the steady output's curvature (a jump has over 5 times);
 *                changes during a fade wait for it; block size leaves it
 *                unchanged (staging off: it takes a stage per call); 40
 *                lossless fades keep the energy within 5%
 *   lossless     an impulse's energy in the lines holds within 1e-4 dB over
 *                2 s (Hadamard, Householder, TVMatrix), 3e-3 dB with delays
 *                of 5-35 samples, shorter than a chunk
 *   dense        a random orthogonal dense matrix keeps an impulse's energy
 *                within 1e-4 dB over 2 s; loaded with a circulant's matrix
 *                (also after a type change and back), the output is that of
 *                the static circulant with its phases set by
 *                setCirculantPhases(), to the bit, and that is within
 *                -100 dB of the TVMatrix base at depth 0 with those phases
 *   decay        with one T60 everywhere, the stored energy falls by
 *                60 dB per T60 within 1%
 *   filters      line i's filter is designed for m_i samples: its gain at
 *                every band gives that band's T60 within 0.2%
 *   fresh        a new FDN, every filter type, renders as one whose ramps
 *                have run out, to the bit: the correctors start at their
 *                design, not ramping from flat
 *   blocks       block size, in-place and mono vs stereo leave the output
 *                unchanged
 *   staged       a redesign while running takes one stage per process()
 *                call (setT60, a group's T60s, a fade's end) and ends at
 *                the design the one-shot path gives, to the bit, whichever
 *                stage the last change finds next; a change in every call
 *                still reaches the last stages; still parameters render as
 *                one-shot, to the bit; before the first process(), turning
 *                it off and reset() design at once
 *   sliced       with setSlicedDesign, the stages take more calls and end
 *                at the one-shot design, to the bit, also for long T60s on
 *                a ModulatedFDN (limit refits) and for a change in every
 *                call; still parameters render as unsliced, to the bit;
 *                turning slicing or staging off, a one-shot redesign or
 *                reset() mid-slice end at the design
 *   corrector slices  with setCorrectorSlice, the corrector's T60s take a
 *                call per slice (the make-up gain with the last) and the
 *                stages end at the one-shot design, to the bit, also with
 *                a change while a corrector's stage waits on its slices,
 *                shelf filters, groups and sliced two-stage designs
 *   partial fade  a fade that moves some lines leaves the others as with
 *                no fade, and the moving ones as when every line moves,
 *                to the bit (identity matrix; FDN and ModulatedFDN)
 *   stable      20 s T60 with TVMatrix, 10 s of noise: finite and bounded
 *   three-band   FDN<4> takes the three-band filter as its attenuation,
 *                designed before any audio
 *   frozen       five octaves frozen among 2 s ones: FDN<8> decays over
 *                10 minutes
 *   keep design  setDelays(d, false) fades without a redesign; a change
 *                waiting behind a redesigning one still redesigns
 */
class FDNTestPatch : public TestPatch, public FDNTestTools {
public:
  // largest |second difference| of y over [from, to)
  static float bend(const float* y, size_t from, size_t to){
    float m = 0;
    for(size_t i = max(from, (size_t)2); i < to; ++i)
      m = max(m, fabsf(y[i] - 2 * y[i - 1] + y[i - 2]));
    return m;
  }

  template<size_t N>
  void testFade(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    int big[N], small[N];
    scaled<N>(1.2f, big);
    scaled<N>(0.9f, small);
    // before it runs, a change is at once
    FDN<N>* f = FDN<N>::create(SR, t60, 2 * 2909 + 1);
    f->setDelays(big);
    CHECK(!f->isFading());
    CHECK_EQUAL(f->getDelay(0), big[0]);
    f->setDelays(FDN<N>::getDefaultDelays());

    // a 997 Hz sine, steady after 1.5 s; the delays change at 1.5 s
    FDN<N>* g = FDN<N>::create(SR, t60, 2 * 2909 + 1);
    g->setFadeLength(0);
    const size_t len = (size_t)(2.5f * SR), at = (size_t)(1.5f * SR);
    float* x = new float[len];
    float* a = new float[len];
    float* b = new float[len];
    for(size_t i = 0; i < len; ++i)
      x[i] = 0.5f * sinf(2 * (float)M_PI * 997 * i / SR);
    for(size_t n = 0; n < len; n += 32){
      if(n == at){
        f->setDelays(big);
        g->setDelays(big);
        CHECK(f->isFading());
        CHECK_EQUAL(f->getDelay(N - 1), big[N - 1]);
        CHECK(!g->isFading());
      }
      f->process(x + n, a + n, 32);
      g->process(x + n, b + n, 32);
    }
    CHECK(!f->isFading());
    float before = bend(a, at - 4800, at);
    float after = bend(a, at + 4800, at + 9600);
    float faded = bend(a, at, at + 4800);
    float jumped = bend(b, at, at + 4800);
    debugMessage("fade bend before, after", before, after);
    debugMessage("fade bend fading, jumping", faded, jumped);
    // the new delays change the steady output: compare with the louder side
    const float steady = max(before, after);
    CHECK(faded < 1.5f * steady);
    CHECK(jumped > 5 * steady);

    // a change during a fade waits for it; the latest is kept
    f->setDelays(small);
    float y[32];
    f->process(x, y, 32);
    f->setDelays(big);
    f->setDelays(FDN<N>::getDefaultDelays());
    CHECK_EQUAL(f->getDelay(0), FDN<N>::getDefaultDelays()[0]);
    impulse(f, 1024 - 32, NULL, false);
    CHECK(f->isFading());
    impulse(f, 1024, NULL, false);
    CHECK(!f->isFading());
    // reset ends a fade at its delays
    f->setDelays(small);
    f->process(x, y, 32);
    CHECK(f->isFading());
    f->reset();
    CHECK(!f->isFading());
    CHECK_EQUAL(f->getDelay(1), small[1]);
    FDN<N>::destroy(f);
    FDN<N>::destroy(g);

    // the block size leaves a fade unchanged (a staged redesign takes a
    // stage per call, so it is block size dependent: off here)
    FDN<N>* p = FDN<N>::create(SR, t60, 2 * 2909 + 1);
    FDN<N>* q = FDN<N>::create(SR, t60, 2 * 2909 + 1);
    p->setStagedUpdate(false);
    q->setStagedUpdate(false);
    const size_t n = 8960, change = 4480; // a multiple of 32 and of 7
    for(size_t i = 0; i < n; i += 32){
      if(i == change)
        p->setDelays(small);
      p->process(x + i, a + i, 32);
    }
    for(size_t i = 0; i < n; i += 7){
      if(i == change)
        q->setDelays(small);
      q->process(x + i, b + i, min((size_t)7, n - i));
    }
    float diff = 0;
    for(size_t i = 0; i < n; ++i)
      diff = max(diff, fabsf(a[i] - b[i]));
    CHECK(diff < 1e-6f);
    FDN<N>::destroy(p);
    FDN<N>::destroy(q);

    // lossless, 40 fades between two sizes: the energy stays bounded
    FDN<N>* l = FDN<N>::create(SR, NULL, 2 * 2909 + 1);
    l->setLossless(true);
    impulse(l, 3200);
    double e0 = stored(l);
    double worst = 0;
    for(int k = 0; k < 40; ++k){
      l->setDelays(k & 1 ? small : big);
      impulse(l, 2048, NULL, false);
      worst = max(worst, stored(l) / e0);
    }
    debugMessage("fade N, lossless energy, worst ratio", (float)N, (float)worst);
    CHECK(worst < 1.05);
    FDN<N>::destroy(l);
    delete[] x;
    delete[] a;
    delete[] b;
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

  /**
   * FDN<N, ThreeBandT60Filter> designs each line with setT60(bands, delay),
   * one design: the same coefficients as a filter given its delay, then its
   * T60s (the generic path's two designs)
   */
  void testThreeBand(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    typedef FDN<16, ThreeBandT60Filter> F;
    F* f = F::create(SR, t60, 2 * 2909 + 1);
    double worst = 0;
    for(size_t i = 0; i < 16; ++i){
      ThreeBandT60Filter* r = ThreeBandT60Filter::create(SR, (float)f->getDelay(i), t60);
      CHECK(sameDesign(f->getFilter(i), r));
      ThreeBandT60Filter::destroy(r);
      const float d = (float)f->getDelay(i);
      const float hz[3] = {0, f->getFilter(i)->getMidFrequency(), SR / 2};
      const float want[3] = {t60[0], ThreeBandT60Filter::interpolateT60(t60, hz[1]), t60[BANDS - 1]};
      for(size_t k = 0; k < 3; ++k){
        float achieved = T60Filter::t60(20 * log10f(f->getFilter(i)->getMagnitude(hz[k])), d, SR);
        worst = max(worst, (double)fabsf(achieved / want[k] - 1));
      }
    }
    debugMessage("three-band lines, worst DC/mid/Nyquist T60 error %", (float)(worst * 100));
    CHECK(worst < 0.001);

    // other crossovers, T60s and delays: the same design either way
    const float other[BANDS] = {1.0f, 1.0f, 1.0f, 0.95f, 0.9f, 0.8f, 0.7f, 0.6f, 0.5f, 0.4f};
    for(size_t i = 0; i < 16; ++i)
      f->getFilter(i)->setCrossovers(125, 8000);
    f->setT60(other);
    int d[16];
    for(size_t i = 0; i < 16; ++i)
      d[i] = 2 * f->getDelay(i) + 1;
    f->setDelays(d);
    for(size_t i = 0; i < 16; ++i){
      ThreeBandT60Filter* r = ThreeBandT60Filter::create(SR, 1000, t60, 125, 8000);
      r->setDelay((float)d[i]);
      r->setT60(other);
      CHECK(sameDesign(f->getFilter(i), r));
      ThreeBandT60Filter::destroy(r);
    }

    // the corrector's ends, as with the shelf
    F* s = F::create(SR, t60);
    float lo = s->getCorrector(0)->getMagnitude(0) * s->getCorrectorGain();
    float hi = s->getCorrector(0)->getMagnitude(SR / 2) * s->getCorrectorGain();
    CHECK_CLOSE(20 * log10f(lo), (float)(10 * log10(energy(s, t60[5]) / energy(s, t60[0]))), 0.01f);
    CHECK_CLOSE(20 * log10f(hi), (float)(10 * log10(energy(s, t60[5]) / energy(s, t60[9]))), 0.01f);
    float y[4800];
    impulse(s, 4800, y);
    CHECK(stored(s) > 0 && stored(s) < 1);
    F::destroy(s);
    F::destroy(f);
  }

  // a fresh FDN renders as one whose create()-time ramps, if any, have run out
  template<size_t N, class A>
  void testFreshDesign(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t n = 4096;
    float* a = new float[n];
    float* b = new float[n];
    FDN<N, A>* fresh = FDN<N, A>::create(SR, t60);
    FDN<N, A>* settled = FDN<N, A>::create(SR, t60);
    impulse(settled, 2 * T60Filter::DEFAULT_RAMP, NULL, false);
    CHECK(!settled->getCorrector(0)->isRamping());
    settled->reset();
    CHECK(!fresh->getCorrector(0)->isRamping());
    CHECK(!fresh->getCorrector(1)->isRamping());
    impulse(fresh, n, a);
    impulse(settled, n, b);
    float worst = 0;
    size_t at = 0;
    for(size_t i = 0; i < n; ++i)
      if(fabsf(a[i] - b[i]) > worst){
        worst = fabsf(a[i] - b[i]);
        at = i;
      }
    if(worst > 0){
      debugMessage("fresh vs settled: worst, at", worst, (float)at);
    }
    CHECK(worst == 0);
    FDN<N, A>::destroy(fresh);
    FDN<N, A>::destroy(settled);
    delete[] a;
    delete[] b;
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

  // the circulant of Mixer<N> with these phases, as a row-major matrix
  template<size_t N>
  static void circulantMatrix(const float* phases, float* m){
    Mixer<N> c(MIXER_CIRCULANT);
    c.setCirculantPhases(phases);
    for(size_t i = 0; i < N; ++i)
      for(size_t j = 0; j < N; ++j)
        m[i * N + j] = c.getCirculantRow()[(j + N - i) % N];
  }

  // a dense matrix: lossless when orthogonal, copied, kept across type
  // changes, and the circulant to the bit when it holds the circulant's
  // matrix; the circulant phases set on the static Mixer render as they did
  // through the TVMatrix base at depth 0
  template<size_t N>
  void testDense(){
    float a[N * N];
    randomOrthogonal<N>(a, 11 + N);
    {
      FDN<N>* f = FDN<N>::create(SR);
      CHECK(f->getDenseMatrix() == NULL);
      f->setLossless(true);
      f->setMatrix(a);
      CHECK(f->getMatrix() == MIXER_DENSE);
      const float first = a[0];
      a[0] = 0;
      CHECK(f->getDenseMatrix()[0] == first);
      a[0] = first;
      impulse(f, 3200);
      double e0 = stored(f);
      impulse(f, (size_t)(2 * SR) - 3200, NULL, false);
      double drift = fabs(10 * log10(stored(f) / e0));
      debugMessage("dense lossless N, drift dB", (float)N, (float)drift);
      CHECK(e0 > 0.1);
      CHECK(drift < 1e-4);
      FDN<N>::destroy(f);
    }
    const size_t LEN = 9600;
    float phases[N / 2 - 1];
    Rng rng(N);
    for(size_t k = 0; k + 1 < N / 2; ++k)
      phases[k] = rng.uniform(-3.1f, 3.1f);
    float c[N * N];
    circulantMatrix<N>(phases, c);
    float* y[4];
    for(int k = 0; k < 4; ++k){
      y[k] = new float[LEN];
      FDN<N>* f = FDN<N>::create(SR);
      f->setT60(1.5f);
      if(k == 0){
        f->setCirculantPhases(phases);
        f->setMatrix(MIXER_CIRCULANT);
      }else if(k == 1){
        f->setMatrix(c);
      }else if(k == 2){
        // a type change and back keeps the dense matrix
        f->setMatrix(c);
        f->setMatrix(MIXER_HADAMARD);
        f->setMatrix(MIXER_DENSE);
      }else{
        TVMatrix<N>& tv = f->getTVMatrix();
        tv.setType(MIXER_CIRCULANT);
        tv.getBase().setCirculantPhases(phases);
        f->setTimeVarying(true);
      }
      impulse(f, LEN, y[k]);
      FDN<N>::destroy(f);
    }
    bool same = true;
    double e = 0, d = 0;
    for(size_t n = 0; n < LEN; ++n){
      same = same && y[1][n] == y[0][n] && y[2][n] == y[0][n];
      e += (double)y[0][n] * y[0][n];
      d += ((double)y[3][n] - y[0][n]) * ((double)y[3][n] - y[0][n]);
    }
    debugMessage("circulant static vs TVMatrix base N, dB", (float)N, (float)(10 * log10(d / e)));
    CHECK(same);
    CHECK(e > 0);
    CHECK(10 * log10(d / e) < -100);
    for(int k = 0; k < 4; ++k)
      delete[] y[k];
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

  // setDelays(d, false) fades without a redesign; setDelays(d) redesigns
  void testKeepDesign(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    FDN<8>* f = FDN<8>::create(SR, t60, 2 * 2909 + 1);
    impulse(f, 64);
    int d[8];
    scaled<8>(1.02f, d);
    const float before = f->getFilter(0)->getMagnitude(1000);
    const float gain = f->getCorrectorGain();
    f->setDelays(d, false);
    CHECK(f->isFading());
    CHECK_EQUAL(f->getDelay(0), d[0]);
    CHECK(f->getFilter(0)->getMagnitude(1000) == before);
    CHECK(f->getCorrectorGain() == gain);
    // a kept change waiting behind a redesigning one still redesigns
    f->setDelays(FDN<8>::getDefaultDelays());
    f->setDelays(d, false);
    impulse(f, 2560, NULL, false);
    CHECK(!f->isFading());
    float m = f->getFilter(0)->getMagnitude(1000);
    CHECK_CLOSE(T60Filter::t60(20 * log10f(m), (float)d[0], SR), t60[5], 0.01f);
    // the kept design is off by the move
    f->setDelays(FDN<8>::getDefaultDelays(), false);
    impulse(f, 2048, NULL, false);
    m = f->getFilter(0)->getMagnitude(1000);
    CHECK_CLOSE(T60Filter::t60(20 * log10f(m), (float)FDN<8>::getDefaultDelays()[0], SR) / t60[5],
                (float)FDN<8>::getDefaultDelays()[0] / d[0], 0.002f);
    FDN<8>::destroy(f);
  }

  // whether line i of a and b holds the same samples, to the bit
  template<size_t N, bool M>
  static bool sameLine(FDN<N, TwoStageT60Filter, 1, M>* a, FDN<N, TwoStageT60Filter, 1, M>* b, size_t i){
    DelayLine<NO_INTERPOLATION>* p = a->getDelayLine(i);
    DelayLine<NO_INTERPOLATION>* q = b->getDelayLine(i);
    return p->getSize() == q->getSize() && p->getWriteIndex() == q->getWriteIndex() &&
      memcmp(p->getData(), q->getData(), p->getSize() * sizeof(float)) == 0;
  }

  // a fade that moves some lines' delays: with the identity matrix each
  // line runs on its own, so a line that moves holds what it does when
  // every line moves, and one that keeps its delay what it does with no
  // fade, to the bit. The lines that move lengthen, leaving the chunk
  // limit (the shortest delay) as it is.
  template<size_t N, bool M>
  void testPartialFade(){
    typedef FDN<N, TwoStageT60Filter, 1, M> F;
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    float identity[N * N] = {};
    for(size_t i = 0; i < N; ++i)
      identity[i * (N + 1)] = 1;
    F* f[3];
    for(size_t j = 0; j < 3; ++j){
      f[j] = F::create(SR, t60, 2 * 2909 + 1);
      f[j]->setMatrix(identity);
      if constexpr(M)
        f[j]->setModulation(14.4f, 2.5f);
    }
    // f[0] moves the longer half, f[1] every line, f[2] none
    int some[N], every[N];
    for(size_t i = 0; i < N; ++i){
      const int d = F::getDefaultDelays()[i];
      every[i] = (int)(d * 1.2f + 0.5f);
      some[i] = i >= N / 2 ? every[i] : d;
    }
    const size_t len = 32 * 160;
    float x[32], y[32];
    Rng rng(N + 11);
    for(size_t n = 0; n < len; n += 32){
      for(size_t k = 0; k < 32; ++k)
        x[k] = n < 2048 ? rng.uniform(-1, 1) : 0;
      if(n == 1024){
        // the design kept: only the reads differ
        f[0]->setDelays(some, false);
        f[1]->setDelays(every, false);
        CHECK(f[0]->isFading());
      }
      for(size_t j = 0; j < 3; ++j)
        f[j]->process(x, y, 32);
    }
    CHECK(!f[0]->isFading());
    bool moved = true, kept = true;
    for(size_t i = 0; i < N; ++i){
      if(i >= N / 2)
        moved = moved && sameLine(f[0], f[1], i);
      else
        kept = kept && sameLine(f[0], f[2], i);
    }
    CHECK(moved);
    CHECK(kept);
    // and the lines that move differ from those that do not
    CHECK(!sameLine(f[0], f[2], N - 1));
    for(size_t j = 0; j < 3; ++j)
      F::destroy(f[j]);
  }

  // the corrector's T60s in slices (setCorrectorSlice): a staged redesign
  // takes the slices' extra calls, its make-up gain arriving with the last
  // slice, and ends at the one-shot design, to the bit; also for a change
  // in every call, a change while a corrector's stage waits on its slices,
  // with sliced two-stage designs, and when staging is turned off, a
  // one-shot redesign or reset() comes mid-slice; still parameters render
  // as unsliced, to the bit
  template<size_t N, class A, size_t G>
  void testCorrectorSlice(size_t bands, bool sliced){
    typedef FDN<N, A, G> F;
    constexpr size_t STAGES = F::STAGES;
    const size_t slices = (BANDS + bands - 1) / bands;
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    float other[BANDS];
    for(size_t k = 0; k < BANDS; ++k)
      other[k] = 0.6f * t60[k];
    F* a = F::create(SR, t60, 2 * 2909 + 1);
    F* b = F::create(SR, t60, 2 * 2909 + 1);
    F* c = F::create(SR, t60, 2 * 2909 + 1);
    CHECK_EQUAL(a->getCorrectorSlice(), BANDS);
    a->setCorrectorSlice(bands);
    CHECK_EQUAL(a->getCorrectorSlice(), bands);
    a->setSlicedDesign(sliced);
    b->setStagedUpdate(false);
    if(G > 1){
      a->setDecayScale(0.7f);
      b->setDecayScale(0.7f);
      c->setDecayScale(0.7f);
    }

    // still parameters: the same render as unsliced, to the bit
    const size_t len = 4800;
    float* x = new float[len];
    float* ya = new float[len];
    float* yc = new float[len];
    Rng rng(N + 5 * G);
    for(size_t i = 0; i < len; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    a->process(x, ya, len);
    c->process(x, yc, len);
    CHECK(memcmp(ya, yc, len * sizeof(float)) == 0);

    // one change: the slices' extra calls, the gain with the last slice
    const float gain = a->getCorrectorGain();
    a->setT60(other);
    b->setT60(other);
    size_t calls = 0, gainCall = 0;
    while(a->isStaging() && calls < 100000){
      impulse(a, 32, NULL, false);
      ++calls;
      if(gainCall == 0 && a->getCorrectorGain() != gain)
        gainCall = calls;
    }
    if(!sliced){
      CHECK_EQUAL(calls, STAGES + slices - 1);
      CHECK_EQUAL(gainCall, N + slices);
    }
    CHECK(calls >= STAGES + slices - 1);
    CHECK(sameDesign(a, b));

    // a change in every call, then still: done at the last change's design
    for(size_t s = 0; s < 3 * STAGES; ++s){
      float t[BANDS];
      for(size_t k = 0; k < BANDS; ++k)
        t[k] = t60[k] * (0.5f + 0.02f * (float)(s % 23));
      a->setT60(t);
      b->setT60(t);
      impulse(a, 32, NULL, false);
    }
    while(a->isStaging())
      impulse(a, 32, NULL, false);
    CHECK(sameDesign(a, b));

    // a change once the T60s are taken, so that a corrector's stage takes
    // them again and waits on their slices, and another while it waits
    for(int during = 0; during < 2; ++during){
      a->setT60(t60);
      b->setT60(t60);
      // to the corrector stages, the line designs done
      for(size_t s = 0; s < N + slices; ++s)
        impulse(a, 32, NULL, false);
      a->setT60(other);
      b->setT60(other);
      impulse(a, 32, NULL, false);
      if(during){
        a->setT60(t60);
        b->setT60(t60);
      }
      while(a->isStaging())
        impulse(a, 32, NULL, false);
      CHECK(sameDesign(a, b));
    }

    // mid-slice, turning staging off, a one-shot redesign and reset() each
    // finish at the design
    for(int how = 0; how < 3; ++how){
      a->setT60(how & 1 ? t60 : other);
      b->setT60(how & 1 ? t60 : other);
      // into the T60s' slices
      for(size_t s = 0; s < N + 2; ++s)
        impulse(a, 32, NULL, false);
      CHECK(a->isStaging());
      if(how == 0){
        a->setStagedUpdate(false);
        a->setStagedUpdate(true);
      }else if(how == 1){
        a->reset();
        CHECK(!a->isStaging());
        impulse(a, 32, NULL, false);
      }else{
        a->setStagedUpdate(false);
        a->setT60(t60);
        b->setT60(t60);
        a->setStagedUpdate(true);
      }
      CHECK(!a->isStaging());
      CHECK(sameDesign(a, b));
    }
    // a slice of 0 is 1, one past the bands is the whole stage
    a->setCorrectorSlice(0);
    CHECK_EQUAL(a->getCorrectorSlice(), (size_t)1);
    a->setCorrectorSlice(BANDS + 1);
    CHECK_EQUAL(a->getCorrectorSlice(), BANDS);
    delete[] x;
    delete[] ya;
    delete[] yc;
    F::destroy(a);
    F::destroy(b);
    F::destroy(c);
  }

  // a staged FDN (the default) and a one-shot one, from the same changes:
  // the staged one designs a stage per process() call and ends at the
  // one-shot design, and renders still parameters to the bit as it does
  template<size_t N, class A, size_t G>
  void testStaged(){
    typedef FDN<N, A, G> F;
    constexpr size_t STAGES = F::STAGES;
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    float other[BANDS];
    for(size_t k = 0; k < BANDS; ++k)
      other[k] = 0.6f * t60[k];
    F* a = F::create(SR, t60, 2 * 2909 + 1);
    F* b = F::create(SR, t60, 2 * 2909 + 1);
    CHECK(a->isStagedUpdate());
    b->setStagedUpdate(false);
    // before the first process(), at once
    a->setT60(other);
    b->setT60(other);
    CHECK(!a->isStaging());
    CHECK(sameDesign(a, b));
    a->setT60(t60);
    b->setT60(t60);

    // still parameters: the same render, to the bit
    const size_t len = 9600;
    float* x = new float[len];
    float* ya = new float[len];
    float* yb = new float[len];
    Rng rng(N + 7 * G);
    for(size_t i = 0; i < len; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    a->process(x, ya, len);
    b->process(x, yb, len);
    CHECK(memcmp(ya, yb, len * sizeof(float)) == 0);

    // one setT60(): a stage per call, nothing designed in the setter's
    float y[32];
    const float before = a->getFilter(0)->getMagnitude(1000);
    const float gain = a->getCorrectorGain();
    if(G > 1){
      a->setGroupT60(G - 1, other);
      b->setGroupT60(G - 1, other);
    }else{
      a->setT60(other);
      b->setT60(other);
    }
    CHECK(a->isStaging());
    CHECK(!b->isStaging());
    CHECK(a->getFilter(N - 1)->getMagnitude(1000) != b->getFilter(N - 1)->getMagnitude(1000));
    CHECK(a->getFilter(0)->getMagnitude(1000) == before);
    impulse(a, 32, NULL, false);
    impulse(b, 32, NULL, false);
    // line 0's stage first, in the call after the change
    if(G == 1){
      CHECK(a->getFilter(0)->getMagnitude(1000) != before);
    }
    for(size_t s = 1; s < STAGES; ++s){
      CHECK(a->isStaging());
      CHECK(!sameDesign(a, b));
      impulse(a, 32, NULL, false);
      impulse(b, 32, NULL, false);
      if(s < N){
        CHECK(a->getCorrectorGain() == gain);
      }
    }
    CHECK(!a->isStaging());
    CHECK(sameDesign(a, b));

    // a change in every call (a moving knob), then still: done STAGES
    // calls after the last change, at the last change's design, whichever
    // stage the last change finds next (each round ends where it started)
    for(size_t r = 0; r < STAGES; ++r){
      // and while it moves, the last stages still take its changes
      const float line = a->getFilter(N - 1)->getMagnitude(1000);
      const float corrector = a->getCorrector(1)->getMagnitude(1000);
      for(size_t s = 0; s < 2 * STAGES + r; ++s){
        float t[BANDS];
        for(size_t k = 0; k < BANDS; ++k)
          t[k] = t60[k] * (0.5f + 0.02f * (float)(s % 23)) * (1 + 0.01f * (float)r);
        a->setT60(t);
        b->setT60(t);
        impulse(a, 32, NULL, false);
        impulse(b, 32, NULL, false);
      }
      CHECK(a->getFilter(N - 1)->getMagnitude(1000) != line);
      CHECK(a->getCorrector(1)->getMagnitude(1000) != corrector);
      for(size_t s = 1; s < STAGES; ++s){
        CHECK(a->isStaging());
        impulse(a, 32, NULL, false);
      }
      CHECK(!a->isStaging());
      CHECK(sameDesign(a, b));
    }

    // a delay change waiting behind a fade: its redesign starts inside
    // process(), at the fade's end
    int big[N], small[N];
    scaled<N>(1.2f, big);
    scaled<N>(0.9f, small);
    a->setDelays(big);
    b->setDelays(big);
    a->process(x, y, 32);
    b->process(x, y, 32);
    a->setDelays(small);
    b->setDelays(small);
    CHECK_EQUAL(a->getDelay(0), small[0]);
    // the first fade's stages (its 32 calls outlast them), then its end
    while(a->isStaging()){
      impulse(a, 32, NULL, false);
      impulse(b, 32, NULL, false);
    }
    CHECK(a->isFading());
    CHECK(sameDesign(a, b));
    size_t calls = 0;
    while(!a->isStaging() && calls++ < 64){
      impulse(a, 32, NULL, false);
      impulse(b, 32, NULL, false);
    }
    CHECK(a->isStaging());
    CHECK(a->isFading());
    CHECK(!sameDesign(a, b));
    while(a->isStaging())
      impulse(a, 32, NULL, false);
    CHECK(sameDesign(a, b));

    // turning staging off, and reset(), complete a staged redesign at once
    a->setT60(other);
    b->setT60(other);
    CHECK(a->isStaging());
    a->setStagedUpdate(false);
    CHECK(!a->isStaging());
    CHECK(sameDesign(a, b));
    a->setStagedUpdate(true);
    a->setT60(t60);
    b->setT60(t60);
    CHECK(a->isStaging());
    a->reset();
    CHECK(!a->isStaging());
    CHECK(sameDesign(a, b));
    delete[] x;
    delete[] ya;
    delete[] yb;
    F::destroy(a);
    F::destroy(b);
  }

  // sliced stages (setSlicedDesign) against one-shot designs: a staged
  // redesign takes more calls than STAGES, ends at the one-shot design, and
  // still parameters render to the bit as unsliced; long T60s on a
  // ModulatedFDN take its line designs through their limit refits
  template<size_t N, bool M>
  void testSliced(){
    typedef FDN<N, TwoStageT60Filter, 1, M> F;
    const float t60[BANDS] = {36.0f, 33.6f, 31.2f, 30.0f, 26.4f, 21.6f, 16.8f, 12.0f, 8.4f, 6.0f};
    float other[BANDS];
    for(size_t k = 0; k < BANDS; ++k)
      other[k] = (M ? 0.67f : 0.08f) * t60[k];
    F* a = F::create(SR, t60, 2 * 2909 + 1);
    F* b = F::create(SR, t60, 2 * 2909 + 1);
    F* c = F::create(SR, t60, 2 * 2909 + 1);
    CHECK(!a->isSlicedDesign());
    a->setSlicedDesign(true);
    CHECK(a->isSlicedDesign());
    b->setStagedUpdate(false);
    if constexpr(M){
      a->setModulation(14.4f, 2.5f);
      b->setModulation(14.4f, 2.5f);
      c->setModulation(14.4f, 2.5f);
    }
    // still parameters: the same render as unsliced, to the bit
    const size_t len = 4800;
    float* x = new float[len];
    float* ya = new float[len];
    float* yc = new float[len];
    Rng rng(N + 3);
    for(size_t i = 0; i < len; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    a->process(x, ya, len);
    c->process(x, yc, len);
    CHECK(memcmp(ya, yc, len * sizeof(float)) == 0);
    CHECK(sameDesign(a, b));

    // one setT60(): the stages take more calls than STAGES, and end at the one-shot design
    a->setT60(other);
    b->setT60(other);
    size_t calls = 0;
    while(a->isStaging() && calls < 100000){
      impulse(a, 32, NULL, false);
      ++calls;
    }
    debugMessage("sliced calls", (int)N, (int)calls);
    CHECK(calls > F::STAGES);
    CHECK(sameDesign(a, b));

    // a change in every call, then still: done at the last change's design
    for(size_t s = 0; s < 3 * F::STAGES; ++s){
      float t[BANDS];
      for(size_t k = 0; k < BANDS; ++k)
        t[k] = t60[k] * (0.5f + 0.02f * (float)(s % 23));
      a->setT60(t);
      b->setT60(t);
      impulse(a, 32, NULL, false);
    }
    while(a->isStaging())
      impulse(a, 32, NULL, false);
    CHECK(sameDesign(a, b));

    // mid-slice, turning slicing or staging off, a one-shot redesign and
    // reset() each finish at the design
    for(int how = 0; how < 4; ++how){
      a->setT60(how & 1 ? t60 : other);
      b->setT60(how & 1 ? t60 : other);
      for(int i = 0; i < 3; ++i)
        impulse(a, 32, NULL, false);
      CHECK(a->isStaging());
      if(how == 0){
        a->setSlicedDesign(false);
        CHECK(!a->isSlicedDesign());
        a->setSlicedDesign(true);
        while(a->isStaging())
          impulse(a, 32, NULL, false);
      }else if(how == 1){
        a->setStagedUpdate(false);
        a->setStagedUpdate(true);
      }else if(how == 2){
        a->reset();
        CHECK(!a->isStaging());
        // running again, for the next change to be staged
        impulse(a, 32, NULL, false);
      }else{
        a->setStagedUpdate(false);
        a->setT60(t60);
        b->setT60(t60);
        a->setStagedUpdate(true);
      }
      CHECK(!a->isStaging());
      CHECK(sameDesign(a, b));
    }
    delete[] x;
    delete[] ya;
    delete[] yc;
    F::destroy(a);
    F::destroy(b);
    F::destroy(c);
  }

  FDNTestPatch(){
    {
      TEST("sliced stages end at the one-shot design");
      testSliced<4, false>();
      testSliced<8, true>();
      testSliced<16, true>();
    }
    {
      TEST("staged redesign ends at the one-shot design");
      testStaged<4, TwoStageT60Filter, 1>();
      testStaged<8, TwoStageT60Filter, 1>();
      testStaged<16, TwoStageT60Filter, 1>();
      testStaged<16, ShelfT60Filter, 1>();
      testStaged<8, TwoStageT60Filter, 2>();
    }
    {
      TEST("delay moves keeping the design");
      testKeepDesign();
    }
    {
      TEST("a fade reads only the lines that move twice");
      testPartialFade<4, false>();
      testPartialFade<8, false>();
      testPartialFade<16, false>();
      testPartialFade<8, true>();
    }
    {
      TEST("corrector T60s in slices end at the one-shot design");
      testCorrectorSlice<4, TwoStageT60Filter, 1>(2, false);
      testCorrectorSlice<8, TwoStageT60Filter, 1>(3, false);
      testCorrectorSlice<16, TwoStageT60Filter, 1>(1, false);
      testCorrectorSlice<8, ShelfT60Filter, 1>(2, false);
      testCorrectorSlice<8, TwoStageT60Filter, 2>(2, false);
      testCorrectorSlice<8, TwoStageT60Filter, 1>(2, true);
    }
    {
      TEST("delay changes crossfade");
      testFade<4>();
      testFade<8>();
      testFade<16>();
    }
    {
      TEST("lossless mode keeps the energy");
      testLossless<4>();
      testLossless<8>();
      testLossless<16>();
    }
    {
      TEST("dense matrix and circulant phases");
      testDense<4>();
      testDense<8>();
      testDense<16>();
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
      TEST("a fresh FDN is at its design");
      testFreshDesign<4, TwoStageT60Filter>();
      testFreshDesign<8, TwoStageT60Filter>();
      testFreshDesign<16, TwoStageT60Filter>();
      testFreshDesign<16, ThreeBandT60Filter>();
      testFreshDesign<8, ShelfT60Filter>();
      testFreshDesign<4, OnePoleT60Filter>();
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
      TEST("three-band lines: one design");
      testThreeBand();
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
      TEST("near-infinite bands stay bounded over 10 minutes");
      // unlimited, from a unit impulse FDN<8> passes 100 by 1 minute
      float frozen[BANDS];
      for(size_t k = 0; k < BANDS; ++k)
        frozen[k] = k < BANDS / 2 ? INFINITY : 2.0f;
      FDN<8>* f = FDN<8>::create(SR, frozen);
      const size_t block = 32, second = (size_t)SR / block;
      float x[block] = {1}, y[block];
      float early = 0, late = 0;
      bool finite = true;
      for(size_t b = 0; b < 600 * second; ++b){
        f->process(x, y, block);
        x[0] = 0;
        float py = 0;
        for(size_t i = 0; i < block; ++i){
          finite = finite && isfinite(y[i]);
          py = max(py, fabsf(y[i]));
        }
        if(b < 10 * second)
          early = max(early, py);
        else if(b >= 540 * second)
          late = max(late, py);
      }
      debugMessage("FDN peak, first 10 s, last minute", early, late);
      CHECK(finite);
      CHECK(late < early);
      FDN<8>::destroy(f);
    }
  }
};
