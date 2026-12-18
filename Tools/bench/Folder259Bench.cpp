/*
 * Host micro-benchmark: Folder259 (Folder259.h) at block size 32, ADAA of
 * order 1 and 2 and off, with and without the tone pole, against the naive fold inline,
 * for a 1 kHz sine at drives of 0.5 V (under the first fold), 3 V and 10 V
 * (deep folding: more thresholds crossed a step, so more divisions). Also
 * the per-sample drive call. Prints ns per sample and, on x86-64, TSC
 * cycles per sample (the TSC counts at its nominal rate, not the core
 * clock, so treat the cycles as a scaled ns figure). Relative figures for
 * one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/Folder259Bench.cpp -o /tmp/Folder259Bench && /tmp/Folder259Bench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "Folder259.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 100;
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
static Cost perSample(F block){
  // 1 kHz is 48 samples a period: the input repeats every 3 blocks
  static float in[3][BLOCK], out[BLOCK];
  for(size_t b = 0; b < 3; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      in[b][i] = sinf(2 * M_PI * (b * BLOCK + i) / 48.0f);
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
  Folder259* f = Folder259::create(48000.0f);
  static float drives[BLOCK];
  printf("%-34s %6s %10s %12s\n", "folder (block 32)", "drive", "ns/sample", "TSC/sample");
  const float levels[3] = {0.5f, 3.0f, 10.0f};
  for(float d : levels){
    Cost c = perSample([d](float* in, float* out){
      for(size_t i = 0; i < BLOCK; ++i)
        out[i] = 0.2f * Folder259::fold(d * in[i]);
    });
    printf("%-34s %6.1f %10.3f %12.2f\n", "naive fold, inline", d, c.ns, c.cycles);
    f->setDrive(d);
    // 2 and 1: ADAA of that order; 0: plain
    for(int order = 2; order >= 0; --order){
      for(int tone = 1; tone >= 0; --tone){
        f->setAntialiasing(order > 0);
        f->setOrder(order);
        f->setTone(tone);
        c = perSample([f](float* in, float* out){ f->process(in, out, BLOCK); });
        char name[48];
        snprintf(name, sizeof(name), "Folder259 %s, tone %s",
                 order == 2 ? "ADAA2" : order ? "ADAA" : "plain", tone ? "on" : "off");
        printf("%-34s %6.1f %10.3f %12.2f\n", name, d, c.ns, c.cycles);
      }
    }
    for(size_t i = 0; i < BLOCK; ++i)
      drives[i] = d;
    f->setAntialiasing(true);
    f->setTone(true);
    for(int order = 2; order >= 1; --order){
      f->setOrder(order);
      c = perSample([f](float* in, float* out){ f->process(in, out, drives, BLOCK); });
      printf("%-34s %6.1f %10.3f %12.2f\n", order == 2 ? "Folder259 ADAA2, tone on, drive[]"
             : "Folder259 ADAA, tone on, drive[]", d, c.ns, c.cycles);
    }
  }
  Folder259::destroy(f);
  return 0;
}
