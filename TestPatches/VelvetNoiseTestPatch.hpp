#include "TestPatch.hpp"
#include "VelvetNoise.h"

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
    v->setNormalised(false);
    v->configure(1500, 0.01f, INFINITY);
    CHECK_EQUAL((float)v->getPulseCount(), 15.0f);
    bool unit = true;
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

  VelvetNoiseTestPatch(){
    testTable();
    testSeeds();
    testProcess();
    testDark();
  }
};
