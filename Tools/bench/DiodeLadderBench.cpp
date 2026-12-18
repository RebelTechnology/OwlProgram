/*
 * Host micro-benchmark: DiodeLadder (DiodeLadder.h) at block size 32: a
 * fixed cutoff, a cutoff changed every block (one coefficient update per
 * block) and a per-sample cutoff (an update every SUBBLOCK samples), on a
 * saw at resonance 0.9, drive 2, at 1x and in the high-quality (2x) mode,
 * against an inline one-pole lowpass. Prints
 * ns per sample and, on x86-64, TSC cycles per sample (the TSC counts at
 * its nominal rate, not the core clock, so treat the cycles as a scaled ns
 * figure). Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/DiodeLadderBench.cpp -o /tmp/DiodeLadderBench && /tmp/DiodeLadderBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "DiodeLadder.h"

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

// the best of five runs of SAMPLES samples of block(in, out, b), per sample
template<class F>
static Cost perSample(F block){
  // a 110 Hz saw, 32 blocks of it
  static float in[32][BLOCK], out[BLOCK];
  for(size_t b = 0; b < 32; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      in[b][i] = 0.5f * (fmodf((b * BLOCK + i) * 110.0f / SR, 1.0f) * 2 - 1);
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    uint64_t t0 = ticks();
    for(long i = 0, b = 0; i < SAMPLES; i += BLOCK, b = (b + 1) & 31){
      block(in[b], out, b);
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
  DiodeLadder* d = DiodeLadder::create(SR);
  d->setResonance(0.9f);
  d->setDrive(2);
  d->setCutoff(1000);
  DiodeLadder* q = DiodeLadder::create(SR);
  q->setHighQuality(true);
  q->setResonance(0.9f);
  q->setDrive(2);
  q->setCutoff(1000);
  static float hz[32][BLOCK];
  for(size_t b = 0; b < 32; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      hz[b][i] = 300 + 3000 * (b * BLOCK + i) / (32.0f * BLOCK);

  float lp = 0;
  auto onePole = [&lp](float* in, float* out, long){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = lp += 0.1f * (in[i] - lp);
  };
  auto fixed = [d](float* in, float* out, long){
    d->process(in, out, BLOCK);
  };
  auto perBlock = [d](float* in, float* out, long b){
    d->setCutoff(hz[b][0]);
    d->process(in, out, BLOCK);
  };
  auto modulated = [d](float* in, float* out, long b){
    d->process(in, out, hz[b], BLOCK);
  };
  auto fixedHQ = [q](float* in, float* out, long){
    q->process(in, out, BLOCK);
  };
  auto modulatedHQ = [q](float* in, float* out, long b){
    q->process(in, out, hz[b], BLOCK);
  };

  struct { const char* name; Cost c; } rows[] = {
    {"one-pole lowpass, inline", perSample(onePole)},
    {"DiodeLadder, fixed cutoff", perSample(fixed)},
    {"DiodeLadder, cutoff per block", perSample(perBlock)},
    {"DiodeLadder, cutoff per sample", perSample(modulated)},
    {"DiodeLadder 2x, fixed cutoff", perSample(fixedHQ)},
    {"DiodeLadder 2x, cutoff per sample", perSample(modulatedHQ)},
  };
  printf("%-34s %10s %12s\n", "diode ladder (block 32)", "ns/sample", "TSC/sample");
  for(auto& r : rows)
    printf("%-34s %10.3f %12.2f\n", r.name, r.c.ns, r.c.cycles);

  DiodeLadder::destroy(d);
  DiodeLadder::destroy(q);
  return 0;
}
