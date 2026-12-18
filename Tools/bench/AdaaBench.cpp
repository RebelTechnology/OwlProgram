/*
 * Host micro-benchmark: Adaa (Adaa.h) at block size 32, each curve with
 * ADAA on and off, against inline tanhf and hard clip, for a 1 kHz sine at
 * 0.5 (mostly in the linear region) and at 3 (driven into saturation). The
 * LUT is 129 points of tanh over +-4. Prints ns per sample and, on x86-64,
 * TSC cycles per sample (the TSC counts at its nominal rate, not the core
 * clock, so treat the cycles as a scaled ns figure). Relative figures for
 * one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/AdaaBench.cpp -o /tmp/AdaaBench && /tmp/AdaaBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "Adaa.h"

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

static float tanhCurve(float x){
  return tanhf(x);
}

int main(){
  Adaa* shapers[3] = {Adaa::create(Adaa::TANH), Adaa::create(Adaa::HARD_CLIP),
                      Adaa::create(tanhCurve, 129, 4.0f)};
  const char* names[3] = {"TANH", "HARD_CLIP", "LUT"};
  auto hard = [](float* in, float* out){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = in[i] > 1.0f ? 1.0f : in[i] < -1.0f ? -1.0f : in[i];
  };
  auto tanh = [](float* in, float* out){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = tanhf(in[i]);
  };
  printf("%-32s %6s %10s %12s\n", "shaper (block 32)", "amp", "ns/sample", "TSC/sample");
  const float amps[2] = {0.5f, 3.0f};
  for(float amp : amps){
    Cost c = perSample(amp, hard);
    printf("%-32s %6.1f %10.3f %12.2f\n", "hard clip, inline", amp, c.ns, c.cycles);
    c = perSample(amp, tanh);
    printf("%-32s %6.1f %10.3f %12.2f\n", "tanhf, inline", amp, c.ns, c.cycles);
    for(int s = 0; s < 3; ++s){
      for(int on = 1; on >= 0; --on){
        Adaa* g = shapers[s];
        g->setAntialiasing(on);
        c = perSample(amp, [g](float* in, float* out){ g->process(in, out, BLOCK); });
        char name[40];
        snprintf(name, sizeof(name), "Adaa %s, %s", names[s], on ? "ADAA" : "plain");
        printf("%-32s %6.1f %10.3f %12.2f\n", name, amp, c.ns, c.cycles);
      }
    }
  }
  for(Adaa* g : shapers)
    Adaa::destroy(g);
  return 0;
}
