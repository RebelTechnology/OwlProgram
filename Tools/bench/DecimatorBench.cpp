/*
 * Host micro-benchmark: Decimator (Decimator.h) at block size 32, each mode,
 * at a reduced rate of 7.3 kHz (no divisor of 48 kHz) and at the full rate,
 * with the quantiser off, at 8 bits and at 8 bits dithered, for a 1 kHz
 * sine, against a naive integer-hold decimator inline. Prints ns per sample
 * and, on x86-64, TSC cycles per sample (the TSC counts at its nominal
 * rate, not the core clock, so treat the cycles as a scaled ns figure).
 * Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/DecimatorBench.cpp -o /tmp/DecimatorBench && /tmp/DecimatorBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "Decimator.h"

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
      in[b][i] = 0.9f * sinf(2 * M_PI * (b * BLOCK + i) / 48.0f);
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
  Decimator* d = Decimator::create(48000.0f);
  static const char* names[] = {"HOLD", "BLEP", "BANDLIMITED"};
  printf("%-34s %8s %10s %12s\n", "decimator (block 32)", "rate", "ns/sample", "TSC/sample");
  const float rates[2] = {7300.0f, 48000.0f};
  for(float rate : rates){
    float ratio = rate / 48000.0f;
    float phase = 0, held = 0;
    Cost c = perSample([&](float* in, float* out){
      for(size_t i = 0; i < BLOCK; ++i){
        phase += ratio;
        if(phase >= 1.0f){
          phase -= 1.0f;
          held = in[i];
        }
        out[i] = held;
      }
    });
    printf("%-34s %8.0f %10.3f %12.2f\n", "naive hold, inline", rate, c.ns, c.cycles);
    d->setRate(rate);
    for(int m = 0; m < Decimator::MODE_COUNT; ++m){
      d->setMode((Decimator::Mode)m);
      for(int q = 0; q < 3; ++q){
        d->setBits(q ? 8.0f : Decimator::MAX_BITS);
        d->setDither(q == 2);
        d->reset();
        c = perSample([d](float* in, float* out){ d->process(in, out, BLOCK); });
        char name[48];
        snprintf(name, sizeof(name), "%s, %s", names[m], q == 0 ? "bits off" : q == 1 ? "8 bits" : "8 bits dithered");
        printf("%-34s %8.0f %10.3f %12.2f\n", name, rate, c.ns, c.cycles);
      }
    }
  }
  Decimator::destroy(d);
  return 0;
}
