#include "TestPatch.hpp"
#include "FDN.h"

/*
 * Unit test for FDN.h, at N = 4, 8 and 16:
 *
 *   defaults     at 44.1-192 kHz, the delays are primes within 5% of the
 *                48 kHz ones scaled, with no dependency of order up to
 *                DEPENDENCY_ORDER; the 48 kHz table at 48 kHz; co-prime at
 *                any rate
 *   dependency   the order rule (Schlecht's thesis, eq. 5.33) flags
 *                Schlecht's degenerate set at order 3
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
 *   corrector    |T| times the make-up is sqrt(E(1 kHz) / E) within 0.05 dB
 *                at every band, E the loop's energy sum; within 0.5 dB of
 *                Jot's sqrt(T60(1 kHz) / T60) for long T60s; flat for equal
 *                T60s
 *   fresh        a new FDN, every filter type, renders as one whose ramps
 *                have run out, to the bit: the correctors start at their
 *                design, not ramping from flat
 *   blocks      block size, in-place and mono vs stereo leave the output
 *                unchanged
 *   staged       a redesign while running takes one stage per process()
 *                call (setT60, a group's T60s, a fade's end, the modulated
 *                reads' return to integer ones) and ends at the design the
 *                one-shot path gives, to the bit, whichever stage the last
 *                change finds next; a change in every call still reaches
 *                the last stages; still parameters render as one-shot, to
 *                the bit; before the first process(), turning it off and
 *                reset() design at once
 *   sliced       with setSlicedDesign, the stages take more calls and end
 *                at the one-shot design, to the bit, also for long T60s on
 *                a ModulatedFDN (limit refits) and for a change in every
 *                call; still parameters render as unsliced, to the bit;
 *                turning slicing or staging off, a one-shot redesign or
 *                reset() mid-slice end at the design
 *   stable      20 s T60 with TVMatrix, 10 s of noise: finite and bounded
 *
 * ModulatedFDN's reads:
 *
 *   off          at depth 0 a ModulatedFDN renders as the FDN, to the bit,
 *                through a fade
 *   pitch        the offsets keep within the depth; their spread doubles
 *                with the depth, their peak slope (the pitch deviation)
 *                with the depth and with the rate; 0.3 ms at 2.5 Hz stays
 *                under 4 cents; a 1 cent limit holds; lines wander apart;
 *                depth 0 glides back to the integer reads
 *   decay        a 1 and a 4 kHz burst decay at the unmodulated T60
 *                within 2% (Hermite and Lagrange-3); crossfaded moves of
 *                that size cost RandomHall480 22% of its 1 kHz T60
 *   made up      the loss the line filters make up is the measured reads'
 *                mean (Hermite and Lagrange-3; less for a read shallower
 *                than a sample), and each filter gives its band's T60 within
 *                0.3% once it is taken off; a frozen band keeps 0 dB; a
 *                deeper read keeps the design; a 7.2 kHz burst gets back
 *                over half the T60 the loss took (within 2.5% of the FDN's);
 *                compensation off, or depth 0 once the offsets are back,
 *                gives the FDN's design and, from a reset, its render
 *   end bands    three-band (N = 8, 16), one-pole and shelf lines make up
 *                the 8 kHz loss alone: each filter's 8 kHz gain is the
 *                FDN's plus the loss within 0.2%, Nyquist at most 0 dB;
 *                3.6 and 7.2 kHz bursts decay at the FDN's T60 within
 *                2.1%, and at 7.2 kHz closer than with the loss left alone
 *   lossless     a 1 kHz burst's stored energy rises by at most 0.05 dB
 *                (0.2 dB at 1 ms and 8 Hz) and falls by at most 0.5 dB over
 *                2 s; 5-35 sample lines stay within 1 dB above; 40 fades
 *                stay within 5%
 *   blocks       block size and a fade leave the render unchanged (staging
 *                off); reset renders it again
 *   keep design  setDelays(d, false) fades without a redesign; a change
 *                waiting behind a redesigning one still redesigns
 *
 * and the grouped FDN (G > 1):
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
  // lines first .. first + count - 1 only, with count > 0
  template<size_t N, class A, size_t G, bool M>
  static double stored(FDN<N, A, G, M>* f, size_t first = 0, size_t count = 0){
    double e = 0;
    for(size_t i = first; i < (count ? first + count : N); ++i){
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

  // len samples in blocks of 32: a unit impulse first if kick, else silence
  template<size_t N, class A, size_t G, bool M>
  static void impulse(FDN<N, A, G, M>* f, size_t len, float* out = NULL, bool kick = true){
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

  // a dependency of order <= order (Schlecht's thesis, eq. 5.33): counts q1 of
  // at most `order` delays and q2 of any number, on disjoint lines (shared
  // lines cancel to a lower order), with q1.m = q2.m. For each q1, whether
  // its sum is reachable with the lines it leaves out.
  static bool dependent(const int* m, size_t n, int order){
    int top = 0;
    for(size_t i = 0; i < n; ++i)
      top = max(top, m[i]);
    const int maxSum = order * top;
    bool* reach = new bool[maxSum + 1];
    bool found = false;
    for(int k = 1; k <= order && !found; ++k){
      int idx[4] = {0, 0, 0, 0};
      while(!found){
        int sum = 0;
        bool in[16] = {};
        for(int j = 0; j < k; ++j){
          sum += m[idx[j]];
          in[idx[j]] = true;
        }
        memset(reach, 0, maxSum + 1);
        reach[0] = true;
        for(size_t i = 0; i < n; ++i)
          if(!in[i])
            for(int s = m[i]; s <= sum; ++s)
              reach[s] = reach[s] || reach[s - m[i]];
        found = reach[sum];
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
    delete[] reach;
    return found;
  }

  static bool isPrime(int p){
    if(p < 2)
      return false;
    for(int d = 2; d * d <= p; ++d)
      if(p % d == 0)
        return false;
    return true;
  }

  template<size_t N>
  void testDefaults(){
    const int order = FDN<N>::DEPENDENCY_ORDER;
    const int* ref = FDN<N>::getDefaultDelays();
    const float rates[] = {44100, 48000, 88200, 96000, 176400, 192000};
    for(float sr : rates){
      int m[N];
      FDN<N>::getDefaultDelays(sr, m);
      bool primes = true, near = true, coprime = true;
      for(size_t i = 0; i < N; ++i){
        primes = primes && isPrime(m[i]);
        near = near && fabsf(m[i] / (ref[i] * sr / 48000) - 1) <= 0.05f;
        for(size_t j = i + 1; j < N; ++j)
          coprime = coprime && gcd(m[i], m[j]) == 1;
      }
      CHECK(primes);
      CHECK(coprime);
      CHECK(near);
      CHECK(!dependent(m, N, order));
      if(sr == 48000){
        CHECK(memcmp(m, ref, sizeof(m)) == 0);
      }
      // the two-stage filter's 16 kHz band needs more than 32 kHz
      FDN<N, ShelfT60Filter>* f = FDN<N, ShelfT60Filter>::create(sr);
      CHECK_EQUAL(f->getDelay(N - 1), m[N - 1]);
      FDN<N, ShelfT60Filter>::destroy(f);
    }
    // co-prime at any rate, the order kept or not
    const float odd[] = {8000, 11025, 16000, 22050, 24000, 32000, 50000, 64000};
    for(float sr : odd){
      int m[N];
      FDN<N>::getDefaultDelays(sr, m);
      bool coprime = true;
      for(size_t i = 0; i < N; ++i)
        for(size_t j = i + 1; j < N; ++j)
          coprime = coprime && isPrime(m[i]) && gcd(m[i], m[j]) == 1;
      CHECK(coprime);
    }
    // the library's own test agrees with this one
    uint16_t ways[4 * 2909 + 1];
    CHECK(FDN<N>::independent(ref, N, ways, sizeof(ways) / sizeof(ways[0])));
  }

  void testDependencies(){
    // Schlecht's degenerate set: 4 * 307 + 907 = 2 * 557 + 1021, order 3
    const int bad[] = {307, 557, 907, 1021};
    CHECK(dependent(bad, 4, 3));
    CHECK(!dependent(bad, 4, 2));
    uint16_t ways[4 * 1021 + 1];
    CHECK(!FDN<4>::independent(bad, 4, ways, sizeof(ways) / sizeof(ways[0])));
    // order 2 with both sides of two: 307 + 1021 = 557 + 771
    const int pair[] = {307, 557, 771, 1021};
    CHECK(dependent(pair, 4, 2));
    // order 1: 49 + 51 = 100
    const int one[] = {49, 51, 100};
    CHECK(dependent(one, 3, 1));
    // order 3 at N = 8 and order 2 at N = 16, neither with both sides that short
    const int d8[] = {1031, 1097, 1307, 1483, 1733, 1933, 2081, 2591};
    const int d16[] = {727, 761, 797, 829, 971, 997, 1061, 1187,
                       1231, 1307, 1429, 1511, 1583, 1801, 1987, 2027};
    CHECK(dependent(d8, 8, 3));
    CHECK(!dependent(d8, 8, 2));
    CHECK(dependent(d16, 16, 2));
  }

  // the default delays times scale, rounded
  template<size_t N>
  static void scaled(float scale, int* d){
    for(size_t i = 0; i < N; ++i)
      d[i] = (int)(FDN<N>::getDefaultDelays()[i] * scale + 0.5f);
  }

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

  static bool sameDesign(const ThreeBandT60Filter* a, const ThreeBandT60Filter* b){
    return memcmp(a->getCoefficients(), b->getCoefficients(), 6 * sizeof(float)) == 0;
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
  // a random orthogonal matrix, row-major: Givens rotations of every pair, in double
  template<size_t M>
  static void randomOrthogonal(float* m, uint32_t seed){
    double q[M * M];
    for(size_t i = 0; i < M * M; ++i)
      q[i] = i % (M + 1) == 0 ? 1 : 0;
    Rng rng(seed);
    for(int sweep = 0; sweep < 3; ++sweep)
      for(size_t a = 0; a < M; ++a)
        for(size_t b = a + 1; b < M; ++b){
          const double t = rng.uniform(-M_PI, M_PI), c = cos(t), s = sin(t);
          for(size_t j = 0; j < M; ++j){
            const double u = q[a * M + j], v = q[b * M + j];
            q[a * M + j] = c * u - s * v;
            q[b * M + j] = s * u + c * v;
          }
        }
    for(size_t i = 0; i < M * M; ++i)
      m[i] = (float)q[i];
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

  // len samples in blocks of 32: a Hann-windowed 20 ms sine burst at hz first, then silence
  template<size_t N, class A, size_t G, bool M>
  static void burst(FDN<N, A, G, M>* f, float hz, size_t len){
    const size_t width = 960;
    float x[32], y[32];
    for(size_t n = 0; n < len; n += 32){
      for(size_t i = 0; i < 32; ++i){
        const size_t t = n + i;
        x[i] = t < width ? sinf(2 * (float)M_PI * hz * t / SR) * 0.5f * (1 - cosf(2 * (float)M_PI * t / width)) : 0;
      }
      f->process(x, y, 32);
    }
  }

  // the T60 of the stored energy after a burst at hz, fitted from 0.1 s to 0.9 s
  template<class F>
  static double burstT60(F* f, float hz){
    burst(f, hz, 4800);
    double e1 = stored(f);
    impulse(f, 38400, NULL, false);
    double e2 = stored(f);
    return 60 / (-10 * log10(e2 / e1) / (38400 / SR));
  }

  // a ModulatedFDN at depth 0 renders as the FDN, to the bit
  template<size_t N>
  void testModulationOff(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t n = 9600;
    float* x = new float[n];
    float* a = new float[n];
    float* b = new float[n];
    Rng rng(3);
    for(size_t i = 0; i < n; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    FDN<N>* f = FDN<N>::create(SR, t60, 2 * 2909 + 1);
    ModulatedFDN<N>* g = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    g->setModulation(0, 2.5f);
    g->setModulationInterpolation(LAGRANGE3_INTERPOLATION);
    CHECK(!g->isModulated());
    int big[N];
    scaled<N>(1.2f, big);
    for(size_t i = 0; i < n; i += 32){
      if(i == 3200){
        f->setDelays(big);
        g->setDelays(big);
      }
      f->process(x + i, a + i, 32);
      g->process(x + i, b + i, 32);
    }
    CHECK(memcmp(a, b, n * sizeof(float)) == 0);
    FDN<N>::destroy(f);
    ModulatedFDN<N>::destroy(g);
    delete[] x;
    delete[] a;
    delete[] b;
  }

  // the offsets stay within the depth; their peak slope, the pitch deviation,
  // scales with depth times rate and keeps to the rate limit; their spread
  // scales with the depth; depth 0 glides back to the integer reads
  template<size_t N>
  void testModulationPitch(){
    struct Run {
      float depth, rate, cents;
      double peak, slope, rms;
    };
    Run runs[] = {
      {14.4f, 2.5f, 100, 0, 0, 0},
      {28.8f, 2.5f, 100, 0, 0, 0},
      {14.4f, 5.0f, 100, 0, 0, 0},
      {28.8f, 5.0f, 1, 0, 0, 0},
    };
    const size_t len = (size_t)(20 * SR);
    for(Run& r : runs){
      ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR);
      f->setModulation(r.depth, r.rate);
      f->setModulationMaxCents(r.cents);
      float x[32] = {}, y[32];
      float last[N] = {};
      double sum = 0;
      size_t count = 0;
      for(size_t n = 0; n < len; n += 32){
        f->process(x, y, 32);
        for(size_t i = 0; i < N; ++i){
          const float o = f->getModulationOffset(i);
          r.peak = max(r.peak, (double)fabsf(o));
          // past the glide from 0 at the start, at the limit
          if(n >= SR)
            r.slope = max(r.slope, (double)fabsf(o - last[i]) / 32);
          sum += (double)o * o;
          last[i] = o;
        }
        ++count;
      }
      r.rms = sqrt(sum / (count * N));
      debugMessage("modulation depth, rate, peak", r.depth, r.rate, (float)r.peak);
      debugMessage("modulation N, rms, cents", (float)N, (float)r.rms, -1200 * log2f(1 - (float)r.slope));
      CHECK(r.peak <= r.depth * 1.0001f);
      if(r.cents > 1){
        CHECK(r.peak > 0.5f * r.depth);
      }
      ModulatedFDN<N>::destroy(f);
    }
    // the same seeds: twice the depth, twice the excursion and slope
    CHECK_CLOSE((float)(runs[1].rms / runs[0].rms), 2.0f, 0.01f);
    CHECK_CLOSE((float)(runs[1].slope / runs[0].slope), 2.0f, 0.02f);
    // twice the rate: twice the slope, about the same excursion
    CHECK_CLOSE((float)(runs[2].slope / runs[0].slope), 2.0f, 0.3f);
    CHECK_CLOSE((float)(runs[2].rms / runs[0].rms), 1.0f, 0.25f);
    // 0.3 ms at 2.5 Hz: under 4 cents, below the limit; held to 1 cent by it
    CHECK(-1200 * log2(1 - runs[0].slope) < 4);
    CHECK(runs[3].slope <= (1 - pow(2, -1 / 1200.0)) * 1.001);
    CHECK(runs[3].slope > 0.9 * (1 - pow(2, -1 / 1200.0)));

    // each line wanders on its own: 200 knots
    ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR);
    f->setModulation(14.4f, 10);
    float x[32] = {}, y[32];
    double c01 = 0, c00 = 0, c11 = 0;
    for(size_t n = 0; n < len; n += 32){
      f->process(x, y, 32);
      const double u = f->getModulationOffset(0), v = f->getModulationOffset(1);
      c01 += u * v;
      c00 += u * u;
      c11 += v * v;
    }
    debugMessage("modulation N, line 0 and 1 correlation", (float)N, (float)(c01 / sqrt(c00 * c11)));
    CHECK(fabs(c01 / sqrt(c00 * c11)) < 0.3);
    f->setModulationRate(2.5f);
    // depth 0: back to 0 at the limit (14.4 samples at 0.056 per sample, 257 samples), then off
    f->setModulationDepth(0);
    CHECK(f->isModulated());
    impulse(f, 320, NULL, false);
    CHECK(!f->isModulated());
    CHECK(f->getModulationOffset(0) == 0);
    // and on again, from 0
    f->setModulationDepth(4);
    CHECK(f->isModulated());
    CHECK(f->getModulationOffset(0) == 0);
    ModulatedFDN<N>::destroy(f);
  }

  // the modulation takes no energy beyond the interpolation's: a burst at 1
  // and 4 kHz decays at the same T60 with and without it; crossfaded moves
  // of the same size lose 22% (docs/randomhall480.md)
  template<size_t N>
  void testModulationDecay(){
    const float bands[] = {1000, 4000};
    for(float hz : bands){
      for(int im = 0; im < 2; ++im){
        FDN<N>* f = FDN<N>::create(SR);
        ModulatedFDN<N>* g = ModulatedFDN<N>::create(SR);
        f->setRampLength(0);
        g->setRampLength(0);
        f->setT60(1.0f);
        g->setT60(1.0f);
        g->setModulation(14.4f, 2.5f);
        g->setModulationInterpolation(im ? LAGRANGE3_INTERPOLATION : HERMITE_INTERPOLATION);
        const double still = burstT60(f, hz);
        const double moving = burstT60(g, hz);
        debugMessage("modulated decay N, Hz, T60 ratio", (float)N, hz, (float)(moving / still));
        CHECK(fabs(moving / still - 1) < 0.02);
        FDN<N>::destroy(f);
        ModulatedFDN<N>::destroy(g);
      }
    }
  }

  // lossless and modulated: the stored energy never grows (the reads are
  // passive), and loses only the interpolation's share; through 40 fades too
  template<size_t N>
  void testModulationLossless(){
    for(int mode = 0; mode < 4; ++mode){
      ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR, NULL, 2 * 2909 + 1);
      f->setLossless(true);
      f->setModulation(mode == 2 ? 48.0f : 14.4f, mode == 2 ? 8.0f : 2.5f);
      if(mode == 1)
        f->setModulationInterpolation(LAGRANGE3_INTERPOLATION);
      if(mode == 3){
        // delays shorter than a chunk: the spans keep to the lines
        int d[N];
        for(size_t i = 0; i < N; ++i)
          d[i] = 5 + 2 * (int)i;
        f->setDelays(d);
      }
      // a burst at 1 kHz, where the interpolation loses next to nothing;
      // an impulse into the short lines, which a burst barely fills
      if(mode == 3)
        impulse(f, 3200);
      else
        burst(f, 1000, 3200);
      double e0 = stored(f), top = 0, bottom = 0;
      for(int k = 0; k < 20; ++k){
        impulse(f, 4800, NULL, false);
        const double db = 10 * log10(stored(f) / e0);
        top = max(top, db);
        bottom = min(bottom, db);
      }
      debugMessage("modulated lossless N, mode, rise dB", (float)N, (float)mode, (float)top);
      debugMessage("modulated lossless N, mode, fall dB", (float)N, (float)mode, (float)bottom);
      CHECK(e0 > 0.01);
      // a faster, deeper read moves more of the stored energy in and out of
      // the lines' last m_i samples, which stored() counts; 5-35 sample lines
      // swing most
      CHECK(top < (mode == 3 ? 1 : mode == 2 ? 0.2 : 0.05));
      if(mode < 3){
        CHECK(bottom > -0.5);
      }
      ModulatedFDN<N>::destroy(f);
    }
    // 40 fades between two sizes, modulated: the energy stays bounded
    int big[N], small[N];
    scaled<N>(1.2f, big);
    scaled<N>(0.9f, small);
    ModulatedFDN<N>* l = ModulatedFDN<N>::create(SR, NULL, 2 * 2909 + 1);
    l->setLossless(true);
    l->setModulation(14.4f, 2.5f);
    impulse(l, 3200);
    double e0 = stored(l);
    double worst = 0;
    for(int k = 0; k < 40; ++k){
      l->setDelays(k & 1 ? small : big);
      impulse(l, 2048, NULL, false);
      worst = max(worst, stored(l) / e0);
    }
    debugMessage("modulated fades N, worst ratio", (float)N, (float)worst);
    CHECK(worst < 1.05);
    ModulatedFDN<N>::destroy(l);
  }

  // block size and a fade leave a modulated render unchanged; reset restarts it
  template<size_t N>
  void testModulationBlocks(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t n = 8960, change = 4480;
    float* x = new float[n];
    float* a = new float[n];
    float* b = new float[n];
    Rng rng(N + 1);
    for(size_t i = 0; i < n; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    int small[N];
    scaled<N>(0.9f, small);
    ModulatedFDN<N>* p = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    ModulatedFDN<N>* q = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    // a staged redesign takes a stage per call: off for the block sizes to agree
    p->setStagedUpdate(false);
    q->setStagedUpdate(false);
    p->setModulation(20, 4);
    q->setModulation(20, 4);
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
    float diff = 0, peak = 0;
    for(size_t i = 0; i < n; ++i){
      diff = max(diff, fabsf(a[i] - b[i]));
      peak = max(peak, fabsf(a[i]));
    }
    CHECK(diff < 1e-6f);
    CHECK(peak > 0.01f);
    // reset: the same render again
    p->reset();
    p->setDelays(FDN<N>::getDefaultDelays());
    q->reset();
    q->setDelays(FDN<N>::getDefaultDelays());
    p->process(x, a, n);
    q->process(x, b, n);
    CHECK(memcmp(a, b, n * sizeof(float)) == 0);
    ModulatedFDN<N>::destroy(p);
    ModulatedFDN<N>::destroy(q);
    delete[] x;
    delete[] a;
    delete[] b;
  }

  // |H| of a read at fraction f, measured: a complex sine at hz through fdnFractionalRead
  static double readMagnitude(float hz, float f, bool lagrange){
    const size_t size = 4096, w = 2048;
    static float c[size], s[size];
    for(size_t t = 0; t < size; ++t){
      const double ph = 2 * M_PI * hz * (double)t / SR;
      c[t] = (float)cos(ph);
      s[t] = (float)sin(ph);
    }
    float rc, rs;
    fdnFractionalRead(c, size - 1, w, &rc, 100, &f, 1, lagrange);
    fdnFractionalRead(s, size - 1, w, &rs, 100, &f, 1, lagrange);
    return sqrt((double)rc * rc + (double)rs * rs);
  }

  // line i's filter gain at band k, as the T60 it gives with the loss l taken off
  template<size_t N>
  static float lineT60(ModulatedFDN<N>* f, size_t i, size_t k, float l){
    const float db = 20 * log10f(f->getFilter(i)->getMagnitude(T60Filter::getBandFrequency(k))) - l;
    return T60Filter::t60(db, (float)f->getDelay(i), SR);
  }

  // the line filters make up the interpolation's mean loss while modulating,
  // and only then: the loss is the measured reads' mean; each filter gives
  // its band's T60 once the loss is taken off; a 7.2 kHz decay keeps over
  // half the T60 the loss took; off, at depth 0, or compensation off, the
  // FDN's design
  template<size_t N>
  void testModulationCompensation(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    for(int im = 0; im < 2; ++im){
      ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR, t60);
      FDN<N>* p = FDN<N>::create(SR, t60);
      f->setRampLength(0);
      p->setRampLength(0);
      f->setModulationInterpolation(im ? LAGRANGE3_INTERPOLATION : HERMITE_INTERPOLATION);
      for(size_t k = 0; k < BANDS; ++k)
        CHECK(f->getModulationLoss(k) == 0);
      f->setModulation(14.4f, 2.5f);
      CHECK(f->isModulationCompensation());
      for(size_t k = 0; k < BANDS; ++k){
        const float hz = T60Filter::getBandFrequency(k) * FDN_LOSS_FREQUENCY;
        double mean = 0;
        const int K = 256;
        for(int j = 0; j < K; ++j)
          mean -= 20 * log10(readMagnitude(hz, (j + 0.5f) / K, im)) / K;
        if(k >= 8)
          debugMessage("compensated loss N, band, dB", (float)N, (float)k, f->getModulationLoss(k));
        CHECK_CLOSE(f->getModulationLoss(k), (float)mean, 0.003f + 0.01f * (float)mean);
        for(size_t i = 0; i < N; ++i)
          CHECK_CLOSE(lineT60(f, i, k, f->getModulationLoss(k)) / t60[k], 1.0f, 0.003f);
      }
      // Hermite: 0.08 and 1.05 dB per pass at 7.2 and 14.4 kHz
      if(!im){
        CHECK_CLOSE(f->getModulationLoss(8), 0.079f, 0.002f);
        CHECK_CLOSE(f->getModulationLoss(9), 1.05f, 0.01f);
      }
      // a deeper read keeps the design; a shallow one, near the samples, loses less
      const float before = f->getFilter(0)->getMagnitude(16000);
      const float deep = f->getModulationLoss(9);
      f->setModulationDepth(20.3f);
      CHECK(f->getFilter(0)->getMagnitude(16000) == before);
      CHECK(f->getModulationLoss(9) == deep);
      f->setModulationDepth(0.25f);
      CHECK(f->getModulationLoss(9) < 0.7f * deep);
      CHECK(f->getFilter(0)->getMagnitude(16000) < before);
      // compensation off, then on again
      f->setModulationCompensation(false);
      for(size_t k = 0; k < BANDS; ++k){
        CHECK(f->getModulationLoss(k) == 0);
        CHECK(f->getFilter(N - 1)->getMagnitude(T60Filter::getBandFrequency(k)) ==
              p->getFilter(N - 1)->getMagnitude(T60Filter::getBandFrequency(k)));
      }
      f->setModulationCompensation(true);
      f->setModulationDepth(14.4f);
      CHECK(f->getModulationLoss(9) == deep);
      // depth 0: the loss stays made up while the offsets glide back, then the FDN's design
      f->setModulationDepth(0);
      CHECK(f->getModulationLoss(9) == deep);
      impulse(f, 960);
      CHECK(!f->isModulated());
      for(size_t k = 0; k < BANDS; ++k)
        CHECK(f->getModulationLoss(k) == 0);
      // and so, from a reset, the FDN's render (once create()'s corrector ramp is over)
      impulse(p, 1024);
      p->reset();
      f->reset();
      const size_t n = 4800;
      float* a = new float[n];
      float* b = new float[n];
      impulse(f, n, a);
      impulse(p, n, b);
      CHECK(memcmp(a, b, n * sizeof(float)) == 0);
      delete[] a;
      delete[] b;
      ModulatedFDN<N>::destroy(f);
      FDN<N>::destroy(p);
    }
    // a frozen band keeps 0 dB: nothing to make up with
    ModulatedFDN<N>* z = ModulatedFDN<N>::create(SR);
    z->setT60(INFINITY);
    z->setModulation(14.4f, 2.5f);
    for(size_t k = 0; k < BANDS; ++k)
      CHECK(z->getFilter(0)->getMagnitude(T60Filter::getBandFrequency(k)) <= 1.0001f);
    ModulatedFDN<N>::destroy(z);
    // 7.2 kHz decays at the FDN's T60, made up; short by the loss, not
    const float hz = 7200;
    double t[3];
    for(int c = 0; c < 3; ++c){
      FDN<N>* f = FDN<N>::create(SR);
      ModulatedFDN<N>* g = ModulatedFDN<N>::create(SR);
      f->setRampLength(0);
      g->setRampLength(0);
      f->setT60(1.0f);
      g->setT60(1.0f);
      g->setModulationCompensation(c == 1);
      g->setModulation(14.4f, 2.5f);
      t[c] = c ? burstT60(g, hz) : burstT60(f, hz);
      FDN<N>::destroy(f);
      ModulatedFDN<N>::destroy(g);
    }
    debugMessage("7.2 kHz T60 ratio N, made up, not", (float)N, (float)(t[1] / t[0]), (float)(t[2] / t[0]));
    // the filters make up the loss at the band centre (from 0.9 times it), less between
    CHECK(t[2] / t[0] < 0.98);
    CHECK(1 - t[1] / t[0] < 0.5 * (1 - t[2] / t[0]));
    CHECK(fabs(t[1] / t[0] - 1) < 0.025);
  }

  // end-band filters make up the 8 kHz octave's loss alone: each line's
  // gain there is the FDN's plus the loss, at most 0 dB at Nyquist; 4 and 8
  // kHz bursts decay at the FDN's T60, made up; 8 kHz short by the loss, not
  template<size_t N, class A>
  void testEndpointCompensation(const char* name){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t band = ModulatedFDN<N, A>::MAKEUP_BAND;
    const float hz = T60Filter::getBandFrequency(band);
    FDN<N, A>* p = FDN<N, A>::create(SR, t60);
    ModulatedFDN<N, A>* g = ModulatedFDN<N, A>::create(SR, t60);
    g->setModulation(14.4f, 2.5f);
    const float loss = g->getModulationLoss(band);
    CHECK(loss > 0.05f);
    for(size_t i = 0; i < N; ++i){
      const float made = 20 * log10f(g->getFilter(i)->getMagnitude(hz) / p->getFilter(i)->getMagnitude(hz));
      CHECK_CLOSE(made, loss, 0.002f * loss);
      CHECK(g->getFilter(i)->getMagnitude(SR / 2) <= 1.0f);
      CHECK(g->getFilter(i)->getMagnitude(SR / 2) > p->getFilter(i)->getMagnitude(SR / 2));
    }
    FDN<N, A>::destroy(p);
    ModulatedFDN<N, A>::destroy(g);
    // where the loss is taken in the 4 and 8 kHz octaves
    const float bursts[] = {4000 * FDN_LOSS_FREQUENCY, hz * FDN_LOSS_FREQUENCY};
    for(float b : bursts){
      double t[3];
      for(int c = 0; c < 3; ++c){
        FDN<N, A>* f = FDN<N, A>::create(SR, t60);
        ModulatedFDN<N, A>* m = ModulatedFDN<N, A>::create(SR, t60);
        f->setRampLength(0);
        m->setRampLength(0);
        m->setModulationCompensation(c == 1);
        m->setModulation(14.4f, 2.5f);
        t[c] = c ? burstT60(m, b) : burstT60(f, b);
        FDN<N, A>::destroy(f);
        ModulatedFDN<N, A>::destroy(m);
      }
      debugMessage(name, b, (float)(t[1] / t[0]), (float)(t[2] / t[0]));
      CHECK(fabs(t[1] / t[0] - 1) < 0.021);
      if(b == bursts[1]){
        CHECK(t[2] / t[0] < 0.99);
        CHECK(fabs(t[1] / t[0] - 1) < 0.5 * (1 - t[2] / t[0]));
      }
    }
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

  // the same target design in every filter, to the bit: each line filter and
  // corrector's magnitude at every band centre, and the make-up gain
  template<size_t N, class A, size_t G, bool M>
  static bool sameDesign(FDN<N, A, G, M>* a, FDN<N, A, G, M>* b){
    bool same = a->getCorrectorGain() == b->getCorrectorGain();
    for(size_t k = 0; k < BANDS; ++k){
      const float hz = T60Filter::getBandFrequency(k);
      for(size_t i = 0; i < N; ++i)
        same = same && a->getFilter(i)->getMagnitude(hz) == b->getFilter(i)->getMagnitude(hz);
      for(size_t c = 0; c < 2; ++c)
        same = same && a->getCorrector(c)->getMagnitude(hz) == b->getCorrector(c)->getMagnitude(hz);
    }
    return same;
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

  // a ModulatedFDN's redesigns inside process(): the return to integer
  // reads (controlStep) staged, ending at the one-shot design
  template<size_t N>
  void testStagedModulation(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    ModulatedFDN<N>* a = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    ModulatedFDN<N>* b = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    b->setStagedUpdate(false);
    a->setModulation(14.4f, 2.5f);
    b->setModulation(14.4f, 2.5f);
    CHECK(!a->isStaging());
    impulse(a, 4800);
    impulse(b, 4800);
    CHECK(sameDesign(a, b));
    a->setModulationDepth(0);
    b->setModulationDepth(0);
    CHECK(!a->isStaging());
    while(b->isModulated()){
      impulse(a, 32, NULL, false);
      impulse(b, 32, NULL, false);
    }
    CHECK(!a->isModulated());
    CHECK(a->getModulationLoss(BANDS - 1) == 0);
    CHECK(a->isStaging());
    CHECK(!sameDesign(a, b));
    for(size_t s = 0; s < ModulatedFDN<N>::STAGES && a->isStaging(); ++s)
      impulse(a, 32, NULL, false);
    CHECK(!a->isStaging());
    CHECK(sameDesign(a, b));
    ModulatedFDN<N>::destroy(a);
    ModulatedFDN<N>::destroy(b);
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
      testStagedModulation<4>();
      testStagedModulation<16>();
    }
    {
      TEST("modulated reads: off renders as before");
      testModulationOff<4>();
      testModulationOff<8>();
      testModulationOff<16>();
    }
    {
      TEST("modulated reads: depth, rate and pitch");
      testModulationPitch<4>();
      testModulationPitch<8>();
      testModulationPitch<16>();
    }
    {
      TEST("modulated reads: no energy loss");
      testModulationDecay<4>();
      testModulationDecay<8>();
      testModulationDecay<16>();
    }
    {
      TEST("modulated reads: interpolation loss made up");
      testModulationCompensation<4>();
      testModulationCompensation<8>();
      testModulationCompensation<16>();
    }
    {
      TEST("modulated reads: end-band filters make up 8 kHz");
      testEndpointCompensation<16, ThreeBandT60Filter>("three-band N 16: Hz, T60 ratio made up, not");
      testEndpointCompensation<8, ThreeBandT60Filter>("three-band N 8: Hz, T60 ratio made up, not");
      testEndpointCompensation<4, OnePoleT60Filter>("one-pole N 4: Hz, T60 ratio made up, not");
      testEndpointCompensation<8, ShelfT60Filter>("shelf N 8: Hz, T60 ratio made up, not");
    }
    {
      TEST("modulated reads: lossless bounded");
      testModulationLossless<4>();
      testModulationLossless<8>();
      testModulationLossless<16>();
    }
    {
      TEST("modulated reads: blocks, fades, reset");
      testModulationBlocks<4>();
      testModulationBlocks<8>();
      testModulationBlocks<16>();
    }
    {
      TEST("delay moves keeping the design");
      testKeepDesign();
    }
    {
      TEST("default delays");
      testDefaults<4>();
      testDefaults<8>();
      testDefaults<16>();
    }
    {
      TEST("dependency check");
      testDependencies();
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
      TEST("tone corrector");
      testCorrector();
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
  }
};
