/*
 * Host micro-benchmark: Governor (Governor.h) at block size 32, against an
 * inline hard clip and tanhf, for a 1 kHz sine below the threshold (0.4)
 * and driven through the knee into saturation (2.0), with ADAA on and off
 * and with the limiter. Prints ns per sample and, on x86-64, TSC cycles per
 * sample (the TSC counts at its nominal rate, not the core clock, so treat
 * the cycles as a scaled ns figure). Relative figures for one machine only:
 * device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/GovernorBench.cpp -o /tmp/GovernorBench && /tmp/GovernorBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "Governor.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 200;
static volatile float sink;

static uint64_t ticks(){
#if defined(__x86_64__)
  return __rdtsc();
#else
  return 0;
#endif
}

struct Cost {
  double ns, cycles;
};

// the best of five runs of SAMPLES samples of block(in, out), per sample
template<class F>
static Cost perSample(float amp, F block){
  // 1 kHz is 48 samples a period: the input repeats every 3 blocks
  static float in[3][BLOCK], out[BLOCK];
  for(size_t b = 0; b < 3; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      in[b][i] = amp * sinf(2 * M_PI * (b * BLOCK + i) / 48.0f);
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    uint64_t t0 = ticks();
    for(long i = 0, b = 0; i < SAMPLES; i += BLOCK, b = b == 2 ? 0 : b + 1){
      block(in[b], out);
      sink = out[0];
    }
    uint64_t t1 = ticks();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    best.ns = dt.count() / SAMPLES < best.ns ? dt.count() / SAMPLES : best.ns;
    best.cycles = (double)(t1 - t0) / SAMPLES < best.cycles ? (double)(t1 - t0) / SAMPLES : best.cycles;
  }
  return best;
}

int main(){
  Governor* adaa = Governor::create(SR);
  Governor* plain = Governor::create(SR);
  plain->setAntialiasing(false);
  Governor* limited = Governor::create(SR);
  limited->setLimiter(0.4f);
  auto hard = [](float* in, float* out){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = in[i] > 1.0f ? 1.0f : in[i] < -1.0f ? -1.0f : in[i];
  };
  auto tanh = [](float* in, float* out){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = tanhf(in[i]);
  };
  auto gov = [](Governor* g){
    return [g](float* in, float* out){ g->process(in, out, BLOCK); };
  };

  struct { const char* name; float amp; Cost c; } rows[] = {
    {"hard clip, inline", 2.0f, perSample(2.0f, hard)},
    {"tanhf, inline", 2.0f, perSample(2.0f, tanh)},
    {"Governor ADAA, below", 0.4f, perSample(0.4f, gov(adaa))},
    {"Governor ADAA, driven", 2.0f, perSample(2.0f, gov(adaa))},
    {"Governor plain, below", 0.4f, perSample(0.4f, gov(plain))},
    {"Governor plain, driven", 2.0f, perSample(2.0f, gov(plain))},
    {"Governor ADAA+limiter, driven", 2.0f, perSample(2.0f, gov(limited))},
  };
  printf("%-32s %6s %10s %12s\n", "clipper (block 32)", "amp", "ns/sample", "TSC/sample");
  for(auto& r : rows)
    printf("%-32s %6.1f %10.3f %12.2f\n", r.name, r.amp, r.c.ns, r.c.cycles);

  Governor::destroy(adaa);
  Governor::destroy(plain);
  Governor::destroy(limited);
  return 0;
}
