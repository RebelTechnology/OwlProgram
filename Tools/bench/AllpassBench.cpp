/*
 * Host micro-benchmark: Allpass, NestedAllpass and ModAllpass (Allpass.h),
 * block process() at block size 32 against the per-sample process(float).
 * Prints ns/sample, for relative comparison on one machine only: device CPU
 * comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/AllpassBench.cpp \
 *     -o /tmp/AllpassBench && /tmp/AllpassBench
 */
#include <stdio.h>
#include <chrono>
#include "Allpass.h"

static const float SR = 48000;
static const int BLOCK = 32;
static const long SAMPLES = 48000L * 200;

static volatile float sink;

template<class F>
static double nsPerSample(F f){
  double best = 1e30;
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    for(long i = 0; i < SAMPLES; i += BLOCK)
      f();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    best = dt.count() / SAMPLES < best ? dt.count() / SAMPLES : best;
  }
  return best;
}

int main(){
  float buf[BLOCK];
  for(int i = 0; i < BLOCK; ++i)
    buf[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;

  // Dattorro's input diffusers and tank delays at 48 kHz (his 29.761 kHz lengths scaled)
  Allpass<>* fixed = Allpass<>::create(227, 0.75f);
  Allpass<>* shortAp = Allpass<>::create(5, 0.75f);
  Allpass<THIRAN_INTERPOLATION>* thiran = Allpass<THIRAN_INTERPOLATION>::create(DelayTime(227.4f), 0.75f);
  Allpass<>* inner = Allpass<>::create(173, 0.6f);
  NestedAllpass<Allpass<>>* nested = NestedAllpass<Allpass<>>::create(1083, 0.5f, inner);
  ModAllpass<LINEAR_INTERPOLATION>* modLinear = ModAllpass<LINEAR_INTERPOLATION>::create(SR, 1083, 26, -0.7f);
  ModAllpass<HERMITE_INTERPOLATION>* modHermite = ModAllpass<HERMITE_INTERPOLATION>::create(SR, 1083, 26, -0.7f);
  modLinear->setRate(1);
  modHermite->setRate(1);

  struct { const char* name; double ns; } rows[] = {
    {"Allpass integer, 227", nsPerSample([&]{ fixed->process(buf, buf, BLOCK); sink = buf[0]; })},
    {"Allpass integer, 227, per sample", nsPerSample([&]{
      for(int i = 0; i < BLOCK; ++i) buf[i] = fixed->process(buf[i]);
      sink = buf[0]; })},
    {"Allpass integer, 5 (chunks of 5)", nsPerSample([&]{ shortAp->process(buf, buf, BLOCK); sink = buf[0]; })},
    {"Allpass Thiran, 227.4", nsPerSample([&]{ thiran->process(buf, buf, BLOCK); sink = buf[0]; })},
    {"NestedAllpass 1083 (173)", nsPerSample([&]{ nested->process(buf, buf, BLOCK); sink = buf[0]; })},
    {"ModAllpass linear, 1083 +- 26, sine", nsPerSample([&]{ modLinear->process(buf, buf, BLOCK); sink = buf[0]; })},
    {"ModAllpass Hermite, 1083 +- 26, sine", nsPerSample([&]{ modHermite->process(buf, buf, BLOCK); sink = buf[0]; })},
  };
  const double ref = rows[0].ns;
  printf("block %d\n%-40s %10s %12s\n", BLOCK, "block", "ns/sample", "vs integer");
  for(auto& r : rows)
    printf("%-40s %10.3f %12.2f\n", r.name, r.ns, r.ns / ref);

  Allpass<>::destroy(fixed);
  Allpass<>::destroy(shortAp);
  Allpass<THIRAN_INTERPOLATION>::destroy(thiran);
  NestedAllpass<Allpass<>>::destroy(nested);
  Allpass<>::destroy(inner);
  ModAllpass<LINEAR_INTERPOLATION>::destroy(modLinear);
  ModAllpass<HERMITE_INTERPOLATION>::destroy(modHermite);
  return 0;
}
