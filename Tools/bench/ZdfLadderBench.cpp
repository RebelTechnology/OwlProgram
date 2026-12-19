/*
 * Host micro-benchmark: ZdfLadder.h at block size 32, resonance 0.9, drive
 * 2, on a 1 kHz sine at full scale: STANDARD and HQ, at the sample rate
 * and oversampled (HQ also with its stages held), with the cutoff set once
 * a block (ramped over it) and
 * with a cutoff per sample, against
 * StateVariableFilter's lowpass at fixed coefficients and with a per-sample
 * tanf, and an inline tanhf. Prints ns per sample and, on x86-64, TSC
 * cycles per sample (the TSC counts at its nominal rate, not the core
 * clock, so treat the cycles as a scaled ns figure), and the share of
 * the Genius 8 voices would take if TSC ticks were its cycles. Relative
 * figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/ZdfLadderBench.cpp -o /tmp/ZdfLadderBench && /tmp/ZdfLadderBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "ZdfLadder.h"
#include "AudioBuffer.h"
#include "StateVariableFilter.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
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
  // STANDARD, HQ, both oversampled, then HQ oversampled with its stages held
  ZdfLadder* ladder[5];
  for(int m = 0; m < 5; ++m){
    ladder[m] = ZdfLadder::create(SR);
    ladder[m]->setMode(m == 1 || m >= 3 ? ZdfLadder::HQ : ZdfLadder::STANDARD);
    ladder[m]->setOversampling(m >= 2);
    ladder[m]->setStageHold(m == 4);
    ladder[m]->setResonance(0.9f);
    ladder[m]->setDrive(2.0f);
  }
  StateVariableFilter* svf = StateVariableFilter::create(SR);
  svf->setLowPass(1000, 0.7f);

  // a slow cutoff walk, 500 to 2000 Hz, so the block ramps are not all zero
  static float cutoff[64][BLOCK];
  for(int b = 0; b < 64; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      cutoff[b][i] = 1000.0f * exp2f(sinf(2 * M_PI * (b * BLOCK + i) / (64.0f * BLOCK)));

  auto tanh = [](float* in, float* out, long){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = tanhf(2.0f * in[i]);
  };
  auto blockRate = [](ZdfLadder* f){
    return [f](float* in, float* out, long n){
      f->setCutoff(cutoff[n & 63][0]);
      f->process(in, out, BLOCK);
    };
  };
  auto audioRate = [](ZdfLadder* f){
    return [f](float* in, float* out, long n){ f->process(in, out, cutoff[n & 63], BLOCK); };
  };
  auto svfFixed = [svf](float* in, float* out, long){
    FloatArray a(in, BLOCK), b(out, BLOCK);
    svf->process(a, b);
  };
  auto svfTan = [svf](float* in, float* out, long n){
    FloatArray a(in, BLOCK), b(out, BLOCK), c(cutoff[n & 63], BLOCK);
    svf->processLowPass(a, c, 0.7f, b);
  };

  struct { const char* name; Cost c; } rows[] = {
    {"tanhf, inline", perSample(tanh)},
    {"SVF lowpass, fixed", perSample(svfFixed)},
    {"SVF processLowPass (tanf)", perSample(svfTan)},
    {"ZdfLadder STANDARD, block", perSample(blockRate(ladder[0]))},
    {"ZdfLadder STANDARD, per sample", perSample(audioRate(ladder[0]))},
    {"ZdfLadder HQ, block", perSample(blockRate(ladder[1]))},
    {"ZdfLadder HQ, per sample", perSample(audioRate(ladder[1]))},
    {"ZdfLadder STANDARD 2x, block", perSample(blockRate(ladder[2]))},
    {"ZdfLadder STANDARD 2x, per sample", perSample(audioRate(ladder[2]))},
    {"ZdfLadder HQ 2x, block", perSample(blockRate(ladder[3]))},
    {"ZdfLadder HQ 2x, per sample", perSample(audioRate(ladder[3]))},
    {"ZdfLadder HQ 2x held, block", perSample(blockRate(ladder[4]))},
    {"ZdfLadder HQ 2x held, per sample", perSample(audioRate(ladder[4]))},
  };
  // taking TSC ticks as Genius cycles: 8 voices' share of its 10000 cycles
  // a sample (its budget is 70% of them)
  printf("%-34s %10s %12s %10s\n", "block 32, 1 kHz full scale", "ns/sample", "TSC/sample",
         "8v Genius");
  for(auto& r : rows)
    printf("%-34s %10.3f %12.2f %9.2f%%\n", r.name, r.c.ns, r.c.cycles,
           100 * 8 * r.c.cycles / 10000);

  for(int m = 0; m < 5; ++m)
    ZdfLadder::destroy(ladder[m]);
  StateVariableFilter::destroy(svf);
  return 0;
}
