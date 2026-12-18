/*
 * Host micro-benchmark: the T60Filter.h designs against a plain one-pole
 * and a 10-stage BiquadFilter (the same EQ as direct-form biquads), block
 * size 32; also the cost of one redesign
 * (a setter call), of a two-stage design past 0 dB at a band (its limit
 * refits), and of designs in slices (beginT60(), designStep()): their
 * total, slices per design and worst slice. Prints ns/sample (ns/design), for relative comparison on
 * one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/T60FilterBench.cpp -o /tmp/T60FilterBench && /tmp/T60FilterBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include "BiquadFilter.h"
#include "T60Filter.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 200;
static volatile float sink;

template<class F>
static double best(long count, F f){
  double t = 1e30;
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    f();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    t = dt.count() / count < t ? dt.count() / count : t;
  }
  return t;
}

// ns/sample of block(in, out) over SAMPLES samples
template<class F>
static double perSample(F block){
  static float in[BLOCK], out[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
  return best(SAMPLES, [&]{
    for(long i = 0; i < SAMPLES; i += BLOCK){
      block(in, out);
      sink = out[0];
    }
  });
}

// designs alternating between a and b, each in slices of budget units
// (beginT60(), designStep()): ns per design, slices per design, and the
// worst slice, each slice's time its best of 5 runs
static void sliced(const char* name, TwoStageT60Filter* f, const float* a, const float* b,
                   float delay, size_t budget){
  TwoStageT60Filter::Design work;
  const int designs = 200;
  static double t[1 << 16];
  size_t slices = 0;
  double total = 1e30;
  for(int rep = 0; rep < 5; ++rep){
    double sum = 0;
    size_t n = 0;
    for(int i = 0; i < designs; ++i){
      f->beginT60(i & 1 ? a : b, delay, &work);
      bool done = false;
      while(!done){
        auto start = std::chrono::steady_clock::now();
        done = f->designStep(budget);
        std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
        if(rep == 0 || dt.count() < t[n])
          t[n] = dt.count();
        sum += dt.count();
        n = n + 1 < (1 << 16) ? n + 1 : n;
      }
    }
    slices = n;
    total = sum / designs < total ? sum / designs : total;
  }
  double worst = 0;
  for(size_t i = 0; i < slices; ++i)
    worst = t[i] > worst ? t[i] : worst;
  printf("%-30s %10.0f %10.1f %10.0f\n", name, total, (double)slices / designs, worst);
}

int main(){
  float t60[T60Filter::BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
  float t60b[T60Filter::BANDS] = {2.0f, 1.9f, 1.8f, 1.7f, 1.5f, 1.2f, 1.0f, 0.8f, 0.6f, 0.4f};
  const float delay = 2000;
  OnePoleT60Filter* op = OnePoleT60Filter::create(SR, delay, t60[0], t60[9]);
  ShelfT60Filter* sh = ShelfT60Filter::create(SR, delay, t60[0], t60[9]);
  ThreeBandT60Filter* tb = ThreeBandT60Filter::create(SR, delay, t60);
  ThreeBandT60Filter* tbr = ThreeBandT60Filter::create(SR, delay, t60);
  TwoStageT60Filter* ts = TwoStageT60Filter::create(SR, delay, t60);
  TwoStageT60Filter* tsr = TwoStageT60Filter::create(SR, delay, t60);
  BiquadFilter* bq = BiquadFilter::create(SR, T60Filter::BANDS);
  for(size_t k = 0; k < T60Filter::BANDS; ++k)
    bq->getFilterStage(k).setPeak(T60Filter::getBandFrequency(k), TwoStageT60Filter::Q,
                                  ts->getBandGains()[k], SR);
  float y1 = 0;

  struct { const char* name; double ns; } rows[] = {
    {"one-pole, inline", perSample([&](float* in, float* out){
      for(size_t i = 0; i < BLOCK; ++i)
        out[i] = y1 = 0.9f * in[i] + 0.1f * y1;
    })},
    {"OnePoleT60Filter", perSample([&](float* in, float* out){ op->process(in, out, BLOCK); })},
    {"ShelfT60Filter", perSample([&](float* in, float* out){ sh->process(in, out, BLOCK); })},
    {"ThreeBandT60Filter", perSample([&](float* in, float* out){ tb->process(in, out, BLOCK); })},
    {"ThreeBandT60Filter, ramping", perSample([&, k = 0L](float* in, float* out) mutable {
      if(k++ % (1024 / BLOCK) == 0)
        tbr->setT60((k / 32) & 1 ? t60 : t60b);
      tbr->process(in, out, BLOCK);
    })},
    {"BiquadFilter, 10 stages", perSample([&](float* in, float* out){ bq->process(in, out, BLOCK); })},
    {"TwoStageT60Filter", perSample([&](float* in, float* out){ ts->process(in, out, BLOCK); })},
    // a ramp of 1024 samples restarted every 1024: always interpolating
    {"TwoStageT60Filter, ramping", perSample([&, k = 0L](float* in, float* out) mutable {
      if(k++ % (1024 / BLOCK) == 0)
        tsr->setT60((k / 32) & 1 ? t60 : t60b);
      tsr->process(in, out, BLOCK);
    })},
  };
  printf("%-30s %10s\n", "filter (block 32)", "ns/sample");
  for(auto& r : rows)
    printf("%-30s %10.3f\n", r.name, r.ns);

  const long designs = 20000;
  struct { const char* name; double ns; } costs[] = {
    {"OnePoleT60Filter::setT60", best(designs, [&]{
      for(long i = 0; i < designs; ++i) op->setT60(i & 1 ? 3.0f : 2.0f, 0.5f);
    })},
    {"ShelfT60Filter::setT60", best(designs, [&]{
      for(long i = 0; i < designs; ++i) sh->setT60(i & 1 ? 3.0f : 2.0f, 0.5f);
    })},
    {"ThreeBandT60Filter::setT60", best(designs, [&]{
      for(long i = 0; i < designs; ++i) tb->setT60(i & 1 ? t60 : t60b);
    })},
    {"TwoStageT60Filter::setT60", best(designs, [&]{
      for(long i = 0; i < designs; ++i) ts->setT60(i & 1 ? t60 : t60b);
    })},
  };
  printf("%-30s %10s\n", "design", "ns/design");
  for(auto& c : costs)
    printf("%-30s %10.0f\n", c.name, c.ns);

  // a design past 0 dB at 16 kHz (as ModulatedFDN's make-up gives at long
  // T60s): limit refits; and both designs in slices of 128 and 512 units
  float frozen[T60Filter::BANDS] = {12.0f, 11.2f, 10.4f, 10.0f, 8.8f, 7.2f, 5.6f, 4.0f, 2.8f, INFINITY};
  float frozenb[T60Filter::BANDS] = {8.0f, 7.6f, 7.2f, 6.8f, 6.0f, 4.8f, 4.0f, 3.2f, 2.4f, INFINITY};
  printf("%-30s %10.0f\n", "TwoStage::setT60, 0 dB band", best(designs / 20, [&]{
    for(long i = 0; i < designs / 20; ++i) ts->setT60(i & 1 ? frozen : frozenb);
  }));
  printf("%-30s %10s %10s %10s\n", "design in slices", "ns/design", "slices", "ns worst");
  sliced("TwoStage, 128 units", ts, t60, t60b, delay, 128);
  sliced("TwoStage, 512 units", ts, t60, t60b, delay, 512);
  sliced("TwoStage, 0 dB band, 128", ts, frozen, frozenb, delay, 128);
  sliced("TwoStage, 0 dB band, 512", ts, frozen, frozenb, delay, 512);

  OnePoleT60Filter::destroy(op);
  ShelfT60Filter::destroy(sh);
  ThreeBandT60Filter::destroy(tb);
  ThreeBandT60Filter::destroy(tbr);
  TwoStageT60Filter::destroy(ts);
  TwoStageT60Filter::destroy(tsr);
  BiquadFilter::destroy(bq);
  return 0;
}
