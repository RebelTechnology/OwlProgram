/*
 * Host micro-benchmark: LowPassGate.h at block size 32 on a 1 kHz sine at
 * full scale, pinged every 0.5 s (so the vactrol moves, attack and decay,
 * and the cutoff with it): LOWPASS, VCA and BOTH at the held control, and
 * BOTH with a control per sample, against StateVariableFilter's lowpass
 * at fixed coefficients and Korg35's LOWPASS (block-rate cutoff). Prints
 * ns per sample and, on x86-64, TSC cycles per sample (the TSC counts at
 * its nominal rate, not the core clock, so treat the cycles as a scaled
 * ns figure). Relative figures for one machine only: device CPU comes
 * from HIL.
 *
 * Device estimate, from the operation count of one sample in LOWPASS or
 * BOTH: about 35 single-precision adds and multiplies (the vactrol 10, the
 * cutoff's tan fraction 8, the folded coefficients 9, the state-variable
 * filter 9), 3 compares or selects and 1 division. At 1 to 1.5 cycles an
 * FPU op and 14 a VDIV, that is 50 to 70 cycles a sample on the Genius's
 * M7 and the Alchemist's M4 alike, near the top of owl-fx-kb 14's 40 to
 * 60; VCA mode is the vactrol alone, about 15. So about 0.5 to 0.7% of the
 * Genius's 10,000 cycles a sample at 48 kHz and 1.4 to 2.0% of the
 * Alchemist's 3,500, per gate. On the host it costs about a third of
 * Korg35 LOWPASS (32 against 94 TSC cycles a sample, Korg35's own estimate
 * 100 to 135), which puts it below that range; VCA mode is 27 there, the
 * vactrol's sample-to-sample dependency setting the pace rather than its
 * operation count. To be replaced by a HIL figure.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/LowPassGateBench.cpp -o /tmp/LowPassGateBench && /tmp/LowPassGateBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "LowPassGate.h"
#include "Korg35.h"
#include "AudioBuffer.h"
#include "StateVariableFilter.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 100;
// a ping every 750 blocks, 0.5 s
static const long PING_BLOCKS = 750;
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
  // 1 kHz is 48 samples a period: the input repeats every 3 blocks
  static float in[3][BLOCK], out[BLOCK];
  for(size_t b = 0; b < 3; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      in[b][i] = sinf(2 * M_PI * (b * BLOCK + i) / 48.0f);
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    uint64_t t0 = ticks();
    long n = 0;
    for(long i = 0, b = 0; i < SAMPLES; i += BLOCK, b = b == 2 ? 0 : b + 1){
      block(in[b], out, n++);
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
  LowPassGate* lpg[3];
  for(int m = 0; m < 3; ++m){
    lpg[m] = LowPassGate::create(SR);
    lpg[m]->setMode((LowPassGate::Mode)m);
    lpg[m]->setQ(2);
  }
  LowPassGate* perSampleLpg = LowPassGate::create(SR);
  Korg35* korg = Korg35::create(SR);
  korg->setResonance(0.9f);
  korg->setDrive(2.0f);
  StateVariableFilter* svf = StateVariableFilter::create(SR);
  svf->setLowPass(1000, 0.7f);

  // a slow control walk, 0.1 to 0.9
  static float control[64][BLOCK];
  for(int b = 0; b < 64; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      control[b][i] = 0.5f + 0.4f * sinf(2 * M_PI * (b * BLOCK + i) / (64.0f * BLOCK));

  auto held = [](LowPassGate* g){
    return [g](float* in, float* out, long n){
      if(n % PING_BLOCKS == 0)
        g->ping(1);
      g->process(in, out, BLOCK);
    };
  };
  auto cv = [perSampleLpg](float* in, float* out, long n){
    if(n % PING_BLOCKS == 0)
      perSampleLpg->ping(1);
    perSampleLpg->process(in, out, control[n & 63], BLOCK);
  };
  auto korgBlock = [korg](float* in, float* out, long n){
    korg->setCutoff(1000.0f + 500.0f * control[n & 63][0]);
    korg->process(in, out, BLOCK);
  };
  auto svfFixed = [svf](float* in, float* out, long){
    FloatArray a(in, BLOCK), b(out, BLOCK);
    svf->process(a, b);
  };

  struct { const char* name; Cost c; } rows[] = {
    {"SVF lowpass, fixed", perSample(svfFixed)},
    {"Korg35 LOWPASS, block", perSample(korgBlock)},
    {"LowPassGate LOWPASS, pinged", perSample(held(lpg[0]))},
    {"LowPassGate VCA, pinged", perSample(held(lpg[1]))},
    {"LowPassGate BOTH, pinged", perSample(held(lpg[2]))},
    {"LowPassGate BOTH, control/sample", perSample(cv)},
  };
  printf("%-34s %10s %12s\n", "block 32, 1 kHz full scale", "ns/sample", "TSC/sample");
  for(auto& r : rows)
    printf("%-34s %10.3f %12.2f\n", r.name, r.c.ns, r.c.cycles);

  for(int m = 0; m < 3; ++m)
    LowPassGate::destroy(lpg[m]);
  LowPassGate::destroy(perSampleLpg);
  Korg35::destroy(korg);
  StateVariableFilter::destroy(svf);
  return 0;
}
