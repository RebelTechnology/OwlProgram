/*
 * Host micro-benchmark: Korg35.h at block size 32, resonance 0.9, drive 2,
 * on a 1 kHz sine at full scale: LOWPASS and HIGHPASS, with the cutoff set
 * once a block (ramped over it) and with a cutoff per sample, against
 * StateVariableFilter's lowpass at fixed coefficients and an inline tanhf.
 * Prints ns per sample and, on x86-64, TSC cycles per sample (the TSC
 * counts at its nominal rate, not the core clock, so treat the cycles as a
 * scaled ns figure). Relative figures for one machine only: device CPU
 * comes from HIL.
 *
 * Device estimate, from the operation count of one sample (cutoff set once
 * a block): about 70 single-precision adds and multiplies and 2 divisions
 * (the two Newton steps), 3 with a cutoff per sample (its tan). At 1 to
 * 1.5 cycles an FPU op and 14 a VDIV, that is 100 to 135 cycles a sample
 * (115 to 150 with a cutoff per sample) on the Genius's M7 and the
 * Alchemist's M4 alike, so about 1.0 to 1.4% of the Genius's 10,000
 * cycles a sample at 48 kHz and 2.9 to 3.9% of the Alchemist's 3,500, per
 * filter. On the host Korg35 costs about 1.6 times ZdfLadder STANDARD
 * (94 against 59 TSC cycles a sample), whose own estimate is 70 to 90,
 * which puts it near the top of that range. To be replaced by a HIL
 * figure.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/Korg35Bench.cpp -o /tmp/Korg35Bench && /tmp/Korg35Bench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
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
  Korg35* filter[2];
  for(int m = 0; m < 2; ++m){
    filter[m] = Korg35::create(SR);
    filter[m]->setMode((Korg35::Mode)m);
    filter[m]->setResonance(0.9f);
    filter[m]->setDrive(2.0f);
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
  auto blockRate = [](Korg35* f){
    return [f](float* in, float* out, long n){
      f->setCutoff(cutoff[n & 63][0]);
      f->process(in, out, BLOCK);
    };
  };
  auto audioRate = [](Korg35* f){
    return [f](float* in, float* out, long n){ f->process(in, out, cutoff[n & 63], BLOCK); };
  };
  auto svfFixed = [svf](float* in, float* out, long){
    FloatArray a(in, BLOCK), b(out, BLOCK);
    svf->process(a, b);
  };

  struct { const char* name; Cost c; } rows[] = {
    {"tanhf, inline", perSample(tanh)},
    {"SVF lowpass, fixed", perSample(svfFixed)},
    {"Korg35 LOWPASS, block", perSample(blockRate(filter[0]))},
    {"Korg35 LOWPASS, per sample", perSample(audioRate(filter[0]))},
    {"Korg35 HIGHPASS, block", perSample(blockRate(filter[1]))},
    {"Korg35 HIGHPASS, per sample", perSample(audioRate(filter[1]))},
  };
  printf("%-32s %10s %12s\n", "block 32, 1 kHz full scale", "ns/sample", "TSC/sample");
  for(auto& r : rows)
    printf("%-32s %10.3f %12.2f\n", r.name, r.c.ns, r.c.cycles);

  for(int m = 0; m < 2; ++m)
    Korg35::destroy(filter[m]);
  StateVariableFilter::destroy(svf);
  return 0;
}
