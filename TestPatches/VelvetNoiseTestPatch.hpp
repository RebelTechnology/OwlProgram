#include <new>
#include "TestPatch.hpp"
#include "VelvetNoise.h"

// Counts allocations, but under the address sanitizer, which owns operator new
#if defined(__SANITIZE_ADDRESS__)
#define VELVET_NO_COUNT
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VELVET_NO_COUNT
#endif
#endif
static size_t velvetAllocations = 0;
#ifndef VELVET_NO_COUNT
void* operator new(size_t size){
  ++velvetAllocations;
  return malloc(size ? size : 1);
}
void* operator new[](size_t size){
  ++velvetAllocations;
  return malloc(size ? size : 1);
}
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
void operator delete[](void* p, size_t) noexcept { free(p); }
#endif

/*
 * Unit test for VelvetNoise and DarkVelvet (VelvetNoise.h).
 *
 * Table: floor(length * density) pulses, one in each grid cell of sr /
 * density samples, ascending, signs balanced; gains on the set T60's
 * exponential envelope (log-gain fit within 0.1%); unit energy when
 * normalised. Determinism: the same seed gives the same table, another seed
 * another; the two outputs differ. Processing: the impulse response is the
 * table exactly at every block length, and noise through the block gives a
 * direct sparse convolution within float rounding. DarkVelvet: pulses move
 * from the bright filters to the dark ones over the length, the DC gain is
 * the table's sum, and the response's high-frequency share falls with time.
 * Fades: the gains follow each law and sum as it says (power for equal
 * power, amplitude otherwise); the output is the two tables' direct
 * convolutions mixed by the law; a table change on DC steps by no more than
 * the law's slope allows, against one jump without a fade; a change during a
 * fade waits for it, then fades on, ending on the newest table exactly;
 * clear() and a zero fade length end a fade; an idle fade is bit-identical;
 * the block length does not change a fade's output; a new fade length
 * during a fade keeps the gain continuous. Running changes: the setter
 * draws nothing, the table applies DRAW_AT_ONCE pulses short of its count
 * samples later (at once for small tables) whatever the block length, and
 * settle() draws it at once. Nothing allocates after create(). The
 * FloatArray process() takes the shorter length. DarkVelvet fades with no
 * step and ends on the new sequence's output; a running setDictionary()
 * keeps the playing pulses on its filters.
 */
class VelvetNoiseTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  template<class V>
  static void impulse(V* v, float* h, size_t n, size_t len, size_t output = 0){
    v->clear();
    float* other = new float[n];
    memset(h, 0, n * sizeof(float));
    h[0] = 1;
    for(size_t i = 0; i < n; i += len){
      size_t m = min(len, n - i);
      if(v->getOutputs() > 1){
        if(output == 0)
          v->process(h + i, h + i, other + i, m);
        else
          v->process(h + i, other + i, h + i, m);
      }else{
        v->process(h + i, h + i, m);
      }
    }
    delete[] other;
  }

  void testTable(){
    TEST("VelvetNoise table: count, grid cells, order, signs, envelope, energy");
    VelvetNoise* v = VelvetNoise::create(SR, 2.0f, 4000);
    const float densities[] = {100, 1000, 1500, 2205, 4000};
    for(float rho : densities){
      v->configure(rho, 1.5f, 0.8f);
      const float td = SR / rho;
      size_t n = v->getPulseCount();
      CHECK_EQUAL((float)n, floorf(1.5f * SR / td));
      bool cells = true, ascending = true;
      int positive = 0;
      double energy = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
      for(size_t m = 0; m < n; ++m){
        double k = v->getOffset(0, m);
        double g = v->getGain(0, m);
        cells = cells && k >= floor(m * (double)td) - 1 && k <= ceil((m + 1) * (double)td - 1) + 1;
        ascending = ascending && (m == 0 || v->getOffset(0, m) > v->getOffset(0, m - 1));
        positive += g > 0;
        energy += g * g;
        double y = log(fabs(g));
        sx += k; sy += y; sxx += k * k; sxy += k * y;
      }
      CHECK(cells);
      CHECK(ascending);
      CHECK(fabs(positive - 0.5 * n) < 3 * sqrt(0.25 * n) + 1);
      CHECK_CLOSE((float)energy, 1.0f, 1e-5f);
      double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
      double t60 = -log(1000.0) / (slope * SR);
      CHECK(fabs(t60 / 0.8 - 1) < 1e-3);
      if(fabs(t60 / 0.8 - 1) >= 1e-3)
        debugMessage("density, T60", rho, (float)t60);
    }
    // flat and unnormalised: every gain +-1
    CHECK(v->isNormalised());
    v->setNormalised(false);
    CHECK(!v->isNormalised());
    v->configure(1500, 0.01f, INFINITY);
    CHECK_EQUAL((float)v->getPulseCount(), 15.0f);
    bool unit = true;
    for(size_t m = 0; m < v->getPulseCount(); ++m)
      unit = unit && fabsf(v->getGain(0, m)) == 1.0f;
    CHECK(unit);
    // a T60 not above 0 is flat, as INFINITY
    v->setT60(-1);
    CHECK(std::isinf(v->getT60()));
    unit = true;
    for(size_t m = 0; m < v->getPulseCount(); ++m)
      unit = unit && fabsf(v->getGain(0, m)) == 1.0f;
    CHECK(unit);
    VelvetNoise::destroy(v);
  }

  void testSeeds(){
    TEST("VelvetNoise seeds: same seed same table, other seed and other output differ");
    VelvetNoise* a = VelvetNoise::create(SR, 0.5f, 2000, 2);
    VelvetNoise* b = VelvetNoise::create(SR, 0.5f, 2000, 2);
    a->configure(2000, 0.5f, 0.3f);
    b->configure(2000, 0.5f, 0.3f);
    a->setSeed(7);
    b->setSeed(7);
    size_t n = a->getPulseCount(), same = 0, sameOut = 0;
    bool equal = true;
    for(size_t m = 0; m < n; ++m)
      equal = equal && a->getOffset(0, m) == b->getOffset(0, m) && a->getGain(1, m) == b->getGain(1, m);
    CHECK(equal);
    b->setSeed(8);
    for(size_t m = 0; m < n; ++m){
      same += a->getOffset(0, m) == b->getOffset(0, m);
      sameOut += a->getOffset(0, m) == a->getOffset(1, m);
    }
    // a pulse lands on the same sample of its 24-sample cell about 1 time in 24
    CHECK(same < n / 10);
    CHECK(sameOut < n / 10);
    VelvetNoise::destroy(a);
    VelvetNoise::destroy(b);
  }

  template<class V>
  void checkImpulse(V* v, bool exact){
    const size_t n = (size_t)(v->getLength() * SR) + 4096;
    float* h = new float[n];
    float* ref = new float[n];
    const size_t lens[] = {1, 7, 32, 64, 65, 100, 256};
    for(size_t output = 0; output < v->getOutputs(); ++output){
      memset(ref, 0, n * sizeof(float));
      for(size_t m = 0; m < v->getPulseCount(); ++m)
        ref[v->getOffset(output, m)] += v->getGain(output, m);
      float* first = new float[n];
      impulse(v, first, n, 32, output);
      for(size_t len : lens){
        impulse(v, h, n, len, output);
        float worst = 0;
        for(size_t i = 0; i < n; ++i)
          worst = max(worst, fabsf(h[i] - (exact ? ref[i] : first[i])));
        CHECK(worst == 0);
        if(worst != 0)
          debugMessage("block, worst", (float)len, worst);
      }
      delete[] first;
    }
    delete[] h;
    delete[] ref;
  }

  void testProcess(){
    TEST("VelvetNoise processing: impulse response is the table at every block length");
    VelvetNoise* v = VelvetNoise::create(SR, 0.3f, 3000, 2);
    v->configure(3000, 0.3f, 0.2f);
    checkImpulse(v, true);
    TEST("VelvetNoise processing: noise matches a direct sparse convolution");
    const size_t n = 32768;
    float* x = new float[n];
    float* y = new float[n];
    RandomSource rng(3);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    v->clear();
    for(size_t i = 0; i < n; i += 32)
      v->process(x + i, y + i, 32);
    double worst = 0;
    for(size_t i = 0; i < n; i += 37){
      double acc = 0;
      for(size_t m = 0; m < v->getPulseCount(); ++m){
        size_t k = v->getOffset(0, m);
        if(k <= i)
          acc += (double)v->getGain(0, m) * x[i - k];
      }
      worst = max(worst, fabs(acc - y[i]));
    }
    CHECK(worst < 1e-5);
    delete[] x;
    delete[] y;
    VelvetNoise::destroy(v);
  }

  void testDark(){
    TEST("DarkVelvet: pulses move from bright to dark filters over the length");
    DarkVelvet* d = DarkVelvet::create(SR, 1.0f, 2000);
    d->configure(2000, 1.0f, 1.0f);
    d->setSpread(0);
    const size_t K = d->getFilterCount();
    const float end = d->getLength() * SR;
    bool exact = true;
    for(size_t m = 0; m < d->getPulseCount(); ++m){
      int j = (int)floorf(d->getOffset(0, m) / end * (K - 1) + 0.5f);
      exact = exact && d->getSlot(0, m) == j;
    }
    CHECK(exact);
    d->setSpread(0.5f);
    double early = 0, late = 0;
    size_t ne = 0, nl = 0, n = d->getPulseCount();
    for(size_t m = 0; m < n; ++m){
      if(m < n / 4){ early += d->getSlot(0, m); ne++; }
      if(m >= 3 * n / 4){ late += d->getSlot(0, m); nl++; }
    }
    CHECK(early / ne < 0.6);
    CHECK(late / nl > K - 1.6);

    TEST("DarkVelvet: unity DC gain, high-frequency share falls over time");
    const size_t len = (size_t)end + 4096;
    float* h = new float[len];
    impulse(d, h, len, 32);
    double sum = 0, table = 0;
    for(size_t i = 0; i < len; ++i)
      sum += h[i];
    for(size_t m = 0; m < n; ++m)
      table += d->getGain(0, m);
    CHECK(fabs(sum - table) < 1e-4);
    // first-difference energy over energy, per quarter: a high-frequency share
    double share[4];
    for(int q = 0; q < 4; ++q){
      double e = 0, de = 0;
      size_t a = (size_t)(q * end / 4), b = (size_t)((q + 1) * end / 4);
      for(size_t i = a + 1; i < b; ++i){
        e += (double)h[i] * h[i];
        double dh = h[i] - h[i - 1];
        de += dh * dh;
      }
      share[q] = de / e;
    }
    CHECK(share[0] > share[1] && share[1] > share[2] && share[2] > share[3]);
    CHECK(share[0] > 4 * share[3]);
    if(!(share[0] > 4 * share[3]))
      debugMessage("share first, last", (float)share[0], (float)share[3]);
    TEST("DarkVelvet: block length does not change the output");
    DarkVelvet* s = DarkVelvet::create(SR, 0.2f, 1500, 2);
    s->configure(1500, 0.2f, 0.15f);
    s->setDictionary(6, 16000, 500);
    checkImpulse(s, false);
    DarkVelvet::destroy(s);
    delete[] h;
    DarkVelvet::destroy(d);
  }

  /** The law's gains at fade position t in (0, 1], in double */
  static void law(CrossfadeLaw l, double t, double& in, double& out){
    if(l == XFADE_EQUAL_POWER){
      in = sin(M_PI_2 * t);
      out = cos(M_PI_2 * t);
    }else if(l == XFADE_EQUAL_GAIN){
      in = sin(M_PI_2 * t) * sin(M_PI_2 * t);
      out = 1 - in;
    }else{
      in = t;
      out = 1 - t;
    }
  }

  /** Sum of output 0's gains */
  static double tableSum(VelvetNoise* v){
    double s = 0;
    for(size_t m = 0; m < v->getPulseCount(); ++m)
      s += v->getGain(0, m);
    return s;
  }

  /** A copy of a sequence's table, convolved directly in double */
  struct Table {
    uint32_t* k[2] = {NULL, NULL};
    float* g[2] = {NULL, NULL};
    size_t n = 0;
    Table(){}
    Table(VelvetNoise* v){
      copy(v);
    }
    void copy(VelvetNoise* v){
      n = v->getPulseCount();
      for(size_t c = 0; c < v->getOutputs(); ++c){
        k[c] = new uint32_t[n];
        g[c] = new float[n];
        for(size_t m = 0; m < n; ++m){
          k[c][m] = v->getOffset(c, m);
          g[c][m] = v->getGain(c, m);
        }
      }
    }
    ~Table(){
      for(size_t c = 0; c < 2; ++c){
        delete[] k[c];
        delete[] g[c];
      }
    }
    double convolve(size_t c, const float* x, size_t i) const {
      double acc = 0;
      for(size_t m = 0; m < n && k[c][m] <= i; ++m)
        acc += (double)g[c][m] * x[i - k[c][m]];
      return acc;
    }
  };

  /** len samples of a constant x through v, in blocks of 32 */
  template<class V>
  static void dc(V* v, float x, float* y, size_t len){
    float in[32];
    for(size_t i = 0; i < 32; ++i)
      in[i] = x;
    for(size_t i = 0; i < len; i += 32)
      v->process(in, y + i, min((size_t)32, len - i));
  }

  void testFadeLaw(){
    TEST("VelvetNoise fade: gains follow the law and sum as it says");
    const size_t N = 2400;
    const CrossfadeLaw laws[] = {XFADE_EQUAL_POWER, XFADE_EQUAL_GAIN, XFADE_LINEAR};
    float* gin = new float[N + 64];
    float* gout = new float[N + 64];
    float* warm = new float[2048];
    for(CrossfadeLaw l : laws){
      VelvetNoise* v = VelvetNoise::create(SR, 0.05f, 2000);
      v->setNormalised(false);
      v->configure(2000, 0.01f, 0.05f);
      const double s = tableSum(v);
      CHECK(fabs(s) > 0.1);
      // from an empty table to the sequence, y = gin s; back again, y = gout s
      v->setLength(0);
      CHECK_EQUAL((float)v->getPulseCount(), 0.0f);
      v->setFadeLength(N, l);
      CHECK(v->getFadeLaw() == l);
      dc(v, 1, warm, 2048);
      v->setLength(0.01f);
      CHECK(v->isChanging());
      dc(v, 1, gin, N + 64);
      CHECK(!v->isFading());
      v->setLength(0);
      dc(v, 1, gout, N + 64);
      double worstLaw = 0, worstSum = 0;
      bool monotonic = true;
      for(size_t n = 0; n < N + 64; ++n){
        double a = gin[n] / s, b = gout[n] / s, ea, eb;
        law(l, min((double)(n + 1) / N, 1.0), ea, eb);
        worstLaw = max(worstLaw, max(fabs(a - ea), fabs(b - eb)));
        double total = l == XFADE_EQUAL_POWER ? a * a + b * b : a + b;
        worstSum = max(worstSum, fabs(total - 1));
        monotonic = monotonic && (n == 0 || (gin[n] / s >= gin[n - 1] / s - 1e-6 && gout[n] / s <= gout[n - 1] / s + 1e-6));
      }
      CHECK(worstLaw < 1e-5);
      CHECK(worstSum < 1e-5);
      CHECK(monotonic);
      if(worstLaw >= 1e-5 || worstSum >= 1e-5)
        debugMessage("law, worst law, worst sum", (float)l, (float)worstLaw, (float)worstSum);
      // the ends: exactly the incoming table once the fade is done
      CHECK_CLOSE(gin[N + 63], (float)s, 1e-5f);
      CHECK_EQUAL(gout[N + 63], 0.0f);
      VelvetNoise::destroy(v);
    }
    delete[] gin;
    delete[] gout;
    delete[] warm;
  }

  void testFadeOutput(){
    TEST("VelvetNoise fade: the output is the two tables' convolutions mixed by the law");
    const size_t N = 2400, pre = 8192, n = pre + N + 2048;
    float* x = new float[n];
    float* y[2] = {new float[n], new float[n]};
    RandomSource rng(5);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    struct Change { CrossfadeLaw law; uint32_t seed; float t60; };
    const Change changes[] = {{XFADE_EQUAL_GAIN, 3, 0.5f}, {XFADE_EQUAL_POWER, 4, 0.2f}};
    for(const Change& ch : changes){
      VelvetNoise* v = VelvetNoise::create(SR, 0.1f, 2000, 2);
      v->configure(2000, 0.1f, 0.2f);
      v->setSeed(3);
      v->setFadeLength(N, ch.law);
      for(size_t i = 0; i < pre; i += 32)
        v->process(x + i, y[0] + i, y[1] + i, 32);
      Table before(v), after;
      v->setSeed(ch.seed);
      // 200 pulses: drawn over 200 - DRAW_AT_ONCE samples, then the fade
      const size_t start = pre + v->getPulseCount() - VelvetNoise::DRAW_AT_ONCE;
      size_t i = pre;
      for(; !v->isFading(); i += 32)
        v->process(x + i, y[0] + i, y[1] + i, 32);
      CHECK(i > start && i <= start + 32);
      after.copy(v);
      v->setT60(ch.t60); // during the fade: waits for it
      CHECK_EQUAL((float)v->getOffset(0, 5), (float)after.k[0][5]);
      for(; i < n; i += 32)
        v->process(x + i, y[0] + i, y[1] + i, 32);
      // the first fade, from before the change
      double worst = 0;
      for(size_t c = 0; c < 2; ++c){
        for(size_t i = pre - 512; i < start + N; ++i){
          double old = before.convolve(c, x, i), gi = 0, go = 1;
          if(i >= start)
            law(ch.law, min((double)(i - start + 1) / N, 1.0), gi, go);
          double ref = go * old + (gi > 0 ? gi * after.convolve(c, x, i) : 0);
          worst = max(worst, fabs(ref - y[c][i]));
        }
      }
      CHECK(worst < 1e-5);
      if(worst >= 1e-5)
        debugMessage("law, worst", (float)ch.law, (float)worst);
      VelvetNoise::destroy(v);
    }
    delete[] x;
    delete[] y[0];
    delete[] y[1];
  }

  void testFadeStep(){
    TEST("VelvetNoise fade: no step at a table change; without a fade, one jump");
    const size_t N = 4800, n = 2048 + N + 512;
    float* y = new float[n];
    for(int faded = 0; faded < 2; ++faded){
      VelvetNoise* v = VelvetNoise::create(SR, 0.05f, 2000);
      v->setNormalised(false);
      v->configure(2000, 0.04f, 0.05f);
      v->setSeed(2);
      if(faded)
        v->setFadeLength(N, XFADE_EQUAL_GAIN);
      dc(v, 1, y, 2048);
      const double s0 = tableSum(v);
      v->setLength(0.02f);
      dc(v, 1, y + 2048, n - 2048);
      const double s1 = tableSum(v);
      double step = 0;
      for(size_t i = 2048; i < n; ++i)
        step = max(step, (double)fabsf(y[i] - y[i - 1]));
      const double jump = fabs(s1 - s0);
      CHECK(jump > 0.05);
      if(faded){
        // the equal-gain law's steepest slope: pi / 2 per fade length
        CHECK(step <= jump * M_PI_2 / N * 1.01 + 1e-6);
        CHECK(fabs(y[n - 1] - s1) < 1e-5);
      }else{
        CHECK(fabs(step - jump) < 1e-5);
      }
      if(faded && step > jump * M_PI_2 / N * 1.01 + 1e-6)
        debugMessage("step, jump", (float)step, (float)jump);
      VelvetNoise::destroy(v);
    }
    delete[] y;
  }

  /** Zeros through v until its change is done; whether it faded on the way */
  static bool runOut(VelvetNoise* v){
    float buf[32];
    bool faded = false;
    for(int b = 0; b < 1000 && v->isChanging(); ++b){
      memset(buf, 0, sizeof(buf));
      v->process(buf, buf, 32);
      faded = faded || v->isFading();
    }
    return faded;
  }

  /** A fresh sequence's gain 7 at 1000 pulses/s, 0.1 s, seed 6 and t60 */
  static float freshGain(float t60){
    VelvetNoise* f = VelvetNoise::create(SR, 0.1f, 2000);
    f->configure(1000, 0.1f, t60);
    f->setSeed(6);
    float g = f->getGain(0, 7);
    VelvetNoise::destroy(f);
    return g;
  }

  void testFadeQueue(){
    TEST("VelvetNoise fade: a change during a fade waits for its end, then fades on");
    const size_t N = 1024, n = 16384;
    float* x = new float[n];
    float* y = new float[n];
    float* z = new float[n];
    RandomSource rng(9);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    VelvetNoise* v = VelvetNoise::create(SR, 0.1f, 2000);
    VelvetNoise* ref = VelvetNoise::create(SR, 0.1f, 2000);
    v->configure(2000, 0.1f, 0.3f);
    v->setFadeLength(N, XFADE_EQUAL_POWER);
    ref->configure(1000, 0.1f, 0.3f);
    ref->setSeed(6);
    // 100 pulses: each change is drawn over 36 samples, then fades
    const size_t count = ref->getPulseCount();
    const size_t delay = count - VelvetNoise::DRAW_AT_ONCE;
    const size_t at = 8192, end = at + 2 * (delay + N);
    for(size_t i = 0; i < at; i += 32)
      v->process(x + i, y + i, 32);
    v->setDensity(1000);
    bool waiting = true, changing = true, faded = false;
    size_t i = at;
    for(; i < end; i += 32){
      if(i == at + N / 2)
        v->setSeed(6);
      changing = changing && v->isChanging();
      v->process(x + i, y + i, 32);
      faded = faded || v->isFading();
      if(v->isFading() && i + 32 < at + delay + N)
        waiting = waiting && v->getPulseCount() == count && v->getSeed() == 6 * (i >= at + N / 2);
    }
    CHECK(waiting);
    CHECK(changing);
    CHECK(faded);
    CHECK(!v->isChanging());
    for(; i < n; i += 32)
      v->process(x + i, y + i, 32);
    for(size_t i = 0; i < n; i += 32)
      ref->process(x + i, z + i, 32);
    // two fades later: the newest table alone, as a fresh sequence's output
    bool same = true;
    for(size_t i = end; i < n; ++i)
      same = same && y[i] == z[i];
    CHECK(same);

    TEST("VelvetNoise fade: clear() and a fade length of 0 end a fade, at the newest settings");
    v->setT60(0.5f);
    v->setT60(0.6f);
    CHECK(v->isChanging());
    v->clear();
    CHECK(!v->isFading());
    CHECK_EQUAL(v->getT60(), 0.6f);
    CHECK(!runOut(v));
    CHECK_EQUAL(v->getGain(0, 7), freshGain(0.6f));
    // a clear() during the fade: the incoming table at once
    v->setT60(0.7f);
    float buf[32] = {};
    while(!v->isFading())
      v->process(buf, buf, 32);
    v->clear();
    CHECK(!v->isChanging());
    CHECK_EQUAL(v->getGain(0, 7), freshGain(0.7f));
    v->setT60(0.8f);
    v->setT60(0.9f);
    v->setFadeLength(0);
    CHECK(!v->isFading());
    CHECK(!runOut(v));
    CHECK_EQUAL(v->getGain(0, 7), freshGain(0.9f));
    v->setT60(1.0f); // at once now
    CHECK(!runOut(v));
    CHECK_EQUAL(v->getGain(0, 7), freshGain(1.0f));
    VelvetNoise::destroy(v);
    VelvetNoise::destroy(ref);
    delete[] x;
    delete[] y;
    delete[] z;
  }

  /** A fade from the first table to a new seed and T60 at sample `at`, in blocks of len */
  template<class V>
  static void fadeRun(V* v, const float* x, float* y, size_t n, size_t at, size_t len){
    v->clear();
    v->setSeed(1);
    v->configure(1500, 0.2f, 0.15f);
    v->settle();
    v->clear();
    for(size_t i = 0; i < at; i += 64)
      v->process(x + i, y + i, min((size_t)64, at - i));
    v->setSeed(2);
    for(size_t i = at; i < n; i += len)
      v->process(x + i, y + i, min(len, n - i));
  }

  template<class V>
  void checkFadeBlocks(V* v){
    const size_t n = 20000, at = 8192;
    float* x = new float[n];
    float* first = new float[n];
    float* y = new float[n];
    RandomSource rng(4);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    v->setFadeLength(4000, XFADE_EQUAL_POWER);
    fadeRun(v, x, first, n, at, 32);
    const size_t lens[] = {1, 7, 64, 65, 100, 256};
    for(size_t len : lens){
      fadeRun(v, x, y, n, at, len);
      float worst = 0;
      for(size_t i = 0; i < n; ++i)
        worst = max(worst, fabsf(y[i] - first[i]));
      CHECK(worst == 0);
      if(worst != 0)
        debugMessage("block, worst", (float)len, worst);
    }
    delete[] x;
    delete[] first;
    delete[] y;
  }

  void testFadeBlocks(){
    TEST("VelvetNoise fade: an idle fade leaves the output bit-identical");
    const size_t n = 8192;
    float* x = new float[n];
    float* y = new float[n];
    float* z = new float[n];
    RandomSource rng(8);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    VelvetNoise* a = VelvetNoise::create(SR, 0.1f, 2000);
    VelvetNoise* b = VelvetNoise::create(SR, 0.1f, 2000);
    a->configure(2000, 0.1f, 0.3f);
    b->configure(2000, 0.1f, 0.3f);
    b->setFadeLength(1000);
    for(size_t i = 0; i < n; i += 32){
      a->process(x + i, y + i, 32);
      b->process(x + i, z + i, 32);
    }
    CHECK(memcmp(y, z, n * sizeof(float)) == 0);
    TEST("VelvetNoise fade: block length does not change a fade's output");
    checkFadeBlocks(a);
    VelvetNoise::destroy(a);
    VelvetNoise::destroy(b);
    delete[] x;
    delete[] y;
    delete[] z;
  }

  void testDarkFade(){
    TEST("DarkVelvet fade: block length does not change a fade's output");
    DarkVelvet* d = DarkVelvet::create(SR, 0.2f, 1500);
    checkFadeBlocks(d);
    DarkVelvet::destroy(d);

    TEST("DarkVelvet fade: no step at a table change; then the new sequence's output");
    const size_t N = 4800, n = 16384, at = 8192;
    float* x = new float[n];
    float* y = new float[n];
    float* z = new float[n];
    RandomSource rng(12);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    for(int faded = 0; faded < 2; ++faded){
      DarkVelvet* v = DarkVelvet::create(SR, 0.1f, 2000);
      v->setNormalised(false);
      v->configure(2000, 0.1f, 0.1f);
      v->setSeed(2);
      if(faded)
        v->setFadeLength(N, XFADE_EQUAL_GAIN);
      dc(v, 1, y, at);
      const double s0 = tableSum(v);
      v->setLength(0.05f);
      dc(v, 1, y + at, n - at);
      const double s1 = tableSum(v);
      double step = 0;
      for(size_t i = at; i < n; ++i)
        step = max(step, (double)fabsf(y[i] - y[i - 1]));
      const double jump = fabs(s1 - s0);
      CHECK(jump > 0.05);
      // unity DC gain: the output settles at the new table's sum
      CHECK(fabs(y[n - 1] - s1) < 1e-4);
      // the filters' responses are positive: no steeper than the fade law
      if(faded){
        CHECK(step <= jump * M_PI_2 / N * 1.01 + 1e-6);
      }else{
        CHECK(step > 0.1 * jump);
      }
      if(faded && step > jump * M_PI_2 / N * 1.01 + 1e-6)
        debugMessage("step, jump", (float)step, (float)jump);
      DarkVelvet::destroy(v);
    }
    // noise: once the fade is done and the filters have forgotten it, the
    // output is the new sequence's
    DarkVelvet* v = DarkVelvet::create(SR, 0.1f, 2000);
    DarkVelvet* ref = DarkVelvet::create(SR, 0.1f, 2000);
    v->configure(2000, 0.1f, 0.1f);
    v->setFadeLength(N, XFADE_EQUAL_POWER);
    ref->configure(2000, 0.1f, 0.1f);
    ref->setSeed(3);
    for(size_t i = 0; i < n; i += 32){
      if(i == 2048)
        v->setSeed(3);
      v->process(x + i, y + i, 32);
      ref->process(x + i, z + i, 32);
    }
    float worst = 0;
    for(size_t i = 2048 + N + 1024; i < n; ++i)
      worst = max(worst, fabsf(y[i] - z[i]));
    CHECK(worst < 1e-5);
    if(worst >= 1e-5)
      debugMessage("worst after the fade", worst);
    DarkVelvet::destroy(v);
    DarkVelvet::destroy(ref);
    delete[] x;
    delete[] y;
    delete[] z;
  }

  void testFadeLengthChange(){
    TEST("VelvetNoise fade: a new fade length during a fade keeps the gain continuous");
    const size_t N = 4800, at = 2048, n = at + 3 * N;
    float* y = new float[n];
    VelvetNoise* v = VelvetNoise::create(SR, 0.05f, 2000);
    v->setNormalised(false);
    v->configure(2000, 0.03f, 0.05f);
    v->setSeed(2);
    v->setFadeLength(N, XFADE_EQUAL_GAIN);
    dc(v, 1, y, at);
    const double s0 = tableSum(v);
    v->setLength(0.015f);
    dc(v, 1, y + at, N / 2);
    // half way: half way through 2N; the running fade keeps its law
    v->setFadeLength(2 * N, XFADE_EQUAL_POWER);
    CHECK(v->getFadeLaw() == XFADE_EQUAL_POWER);
    CHECK(v->isFading());
    dc(v, 1, y + at + N / 2, n - at - N / 2);
    CHECK(!v->isFading());
    const double s1 = tableSum(v);
    const double jump = fabs(s1 - s0);
    CHECK(jump > 0.05);
    double step = 0;
    for(size_t i = at; i < n; ++i)
      step = max(step, (double)fabsf(y[i] - y[i - 1]));
    CHECK(step <= jump * M_PI_2 / N * 1.01 + 1e-6);
    if(step > jump * M_PI_2 / N * 1.01 + 1e-6)
      debugMessage("step, jump", (float)step, (float)jump);
    // three quarters of the way: N / 2 samples after the change
    double gi, go;
    law(XFADE_EQUAL_GAIN, 0.75, gi, go);
    CHECK(fabs(y[at + N - 1] - (go * s0 + gi * s1)) < 1e-4 * jump);
    CHECK(fabs(y[n - 1] - s1) < 1e-5);
    VelvetNoise::destroy(v);
    delete[] y;
  }

  /** n samples of x through v in blocks of len, changing to seed 5 and length at `at` */
  void runChange(VelvetNoise* v, const float* x, float* y, size_t n, size_t at,
                        size_t len, float length){
    for(size_t i = 0; i < at; i += 32)
      v->process(x + i, y + i, min((size_t)32, at - i));
    const uint32_t k3 = v->getOffset(0, 3);
    const size_t count = v->getPulseCount();
    v->setSeed(5);
    v->setLength(length);
    // the setter draws nothing
    CHECK(v->isChanging());
    CHECK(v->getPulseCount() == count && v->getOffset(0, 3) == k3);
    for(size_t i = at; i < n; i += len)
      v->process(x + i, y + i, min(len, n - i));
  }

  void testRunningDraw(){
    TEST("VelvetNoise draw: a running change applies DRAW_AT_ONCE pulses short of its count later");
    const size_t n = 16384, at = 4096, F = 1000;
    float* x = new float[n];
    float* y = new float[n];
    float* za = new float[n];
    float* zb = new float[n];
    RandomSource rng(21);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    // 400 pulses to 300 (drawn over 236 samples), and to 60 (at once)
    const float lengths[] = {0.15f, 0.03f};
    for(float length : lengths){
      for(int faded = 0; faded < 2; ++faded){
        VelvetNoise* v = VelvetNoise::create(SR, 0.2f, 2000);
        VelvetNoise* a = VelvetNoise::create(SR, 0.2f, 2000);
        VelvetNoise* b = VelvetNoise::create(SR, 0.2f, 2000);
        v->configure(2000, 0.2f, 0.2f);
        a->configure(2000, 0.2f, 0.2f);
        b->configure(2000, length, 0.2f);
        b->setSeed(5);
        if(faded)
          v->setFadeLength(F, XFADE_EQUAL_POWER);
        const size_t count = b->getPulseCount();
        const size_t delay = count > VelvetNoise::DRAW_AT_ONCE ? count - VelvetNoise::DRAW_AT_ONCE : 0;
        CHECK_EQUAL((float)delay, length > 0.1f ? 236.0f : 0.0f);
        for(size_t i = 0; i < n; i += 32){
          a->process(x + i, za + i, 32);
          b->process(x + i, zb + i, 32);
        }
        const size_t lens[] = {7, 32, 100};
        for(size_t len : lens){
          v->clear();
          v->setSeed(0);
          v->configure(2000, 0.2f, 0.2f);
          v->settle();
          v->clear();
          runChange(v, x, y, n, at, len, length);
          const size_t on = at + delay + (faded ? F : 0);
          bool before = true, after = true;
          for(size_t i = 0; i < at + delay; ++i)
            before = before && y[i] == za[i];
          for(size_t i = on; i < n; ++i)
            after = after && y[i] == zb[i];
          CHECK(before);
          CHECK(after);
          if(faded){
            CHECK(y[at + delay + F / 2] != za[at + delay + F / 2] && y[at + delay + F / 2] != zb[at + delay + F / 2]);
          }
          CHECK(!v->isChanging());
          if(!before || !after)
            debugMessage("length, faded, block", length, (float)faded, (float)len);
        }
        VelvetNoise::destroy(v);
        VelvetNoise::destroy(a);
        VelvetNoise::destroy(b);
      }
    }
    TEST("VelvetNoise draw: settle() applies a running change at once");
    VelvetNoise* v = VelvetNoise::create(SR, 0.2f, 2000);
    VelvetNoise* b = VelvetNoise::create(SR, 0.2f, 2000);
    v->setFadeLength(F);
    v->process(x, y, 32);
    v->setSeed(9);
    v->setT60(0.3f);
    CHECK(v->isChanging());
    v->settle();
    CHECK(!v->isChanging());
    b->setSeed(9);
    b->setT60(0.3f);
    bool same = v->getPulseCount() == b->getPulseCount();
    for(size_t m = 0; same && m < b->getPulseCount(); ++m)
      same = v->getOffset(0, m) == b->getOffset(0, m) && v->getGain(0, m) == b->getGain(0, m);
    CHECK(same);
    VelvetNoise::destroy(v);
    VelvetNoise::destroy(b);
    delete[] x;
    delete[] y;
    delete[] za;
    delete[] zb;
  }

  void testNoAllocation(){
    TEST("VelvetNoise: nothing allocates after create(), fades and draws included");
    float* x = new float[256];
    memset(x, 0, 256 * sizeof(float));
    x[0] = 1;
    VelvetNoise* v = VelvetNoise::create(SR, 0.2f, 2000, 2);
    DarkVelvet* d = DarkVelvet::create(SR, 0.2f, 2000, 2);
    const size_t before = velvetAllocations;
    VelvetNoise* both[] = {v, d};
    for(VelvetNoise* s : both){
      s->setFadeLength(512, XFADE_EQUAL_POWER);
      s->setSeed(3);
      for(int k = 0; k < 40; ++k){
        if(k % 4 == 0)
          s->setT60(0.1f + 0.01f * k);
        if(k == 9)
          s->setFadeLength(1024);
        s->process(x, x + 64, x + 128, 64);
      }
      s->setFadeLength(0);
      s->setDensity(1000);
      s->process(x, x + 64, x + 128, 64);
      s->clear();
    }
    d->setDictionary(3, 10000, 2000);
    d->setSpread(0.2f);
    d->process(x, x + 64, x + 128, 64);
#ifndef VELVET_NO_COUNT
    CHECK_EQUAL((float)(velvetAllocations - before), 0.0f);
#else
    (void)before;
#endif
    VelvetNoise::destroy(v);
    DarkVelvet::destroy(d);
    delete[] x;
  }

  void testShortInput(){
    TEST("VelvetNoise processing: FloatArray process() takes the shorter length");
    VelvetNoise* v = VelvetNoise::create(SR, 0.01f, 2000);
    VelvetNoise* ref = VelvetNoise::create(SR, 0.01f, 2000);
    float h[64] = {}, r[64] = {};
    h[0] = 1;
    ref->process(h, r, 64);
    FloatArray in = FloatArray::create(16);
    FloatArray out = FloatArray::create(64);
    in.clear();
    in[0] = 1;
    out.setAll(7);
    v->process(in, out);
    bool head = true, tail = true;
    for(size_t i = 0; i < 16; ++i)
      head = head && out[i] == r[i];
    for(size_t i = 16; i < 64; ++i)
      tail = tail && out[i] == 7;
    CHECK(head);
    CHECK(tail);
    // a longer input: as many frames as the output
    FloatArray longIn = FloatArray::create(64);
    FloatArray shortOut = FloatArray::create(16);
    longIn.clear();
    longIn[0] = 1;
    v->clear();
    v->process(longIn, shortOut);
    head = true;
    for(size_t i = 0; i < 16; ++i)
      head = head && shortOut[i] == r[i];
    CHECK(head);
    FloatArray::destroy(in);
    FloatArray::destroy(out);
    FloatArray::destroy(longIn);
    FloatArray::destroy(shortOut);
    VelvetNoise::destroy(v);
    VelvetNoise::destroy(ref);
  }

  void testDarkDictionary(){
    TEST("DarkVelvet: a running setDictionary() keeps the playing pulses on its filters, then reassigns them");
    float x[64] = {};
    DarkVelvet* d = DarkVelvet::create(SR, 0.2f, 2000);
    DarkVelvet* ref = DarkVelvet::create(SR, 0.2f, 2000);
    d->configure(2000, 0.2f, 0.2f);
    ref->configure(2000, 0.2f, 0.2f);
    ref->setDictionary(3, 10000, 2000);
    d->setFadeLength(1000);
    d->process(x, x, 64);
    d->setDictionary(3, 10000, 2000);
    CHECK(d->isChanging());
    CHECK(!d->isFading());
    bool range = true;
    for(size_t m = 0; m < d->getPulseCount(); ++m)
      range = range && d->getSlot(0, m) < 3;
    CHECK(range);
    CHECK(!runOut(d));
    bool same = d->getPulseCount() == ref->getPulseCount();
    for(size_t m = 0; same && m < ref->getPulseCount(); ++m)
      same = d->getSlot(0, m) == ref->getSlot(0, m) && d->getGain(0, m) == ref->getGain(0, m);
    CHECK(same);
    DarkVelvet::destroy(d);
    DarkVelvet::destroy(ref);
  }

  VelvetNoiseTestPatch(){
    testTable();
    testSeeds();
    testProcess();
    testDark();
    testFadeLaw();
    testFadeOutput();
    testFadeStep();
    testFadeQueue();
    testFadeBlocks();
    testDarkFade();
    testFadeLengthChange();
    testRunningDraw();
    testNoAllocation();
    testShortInput();
    testDarkDictionary();
  }
};
