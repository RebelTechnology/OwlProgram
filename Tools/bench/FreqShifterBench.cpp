/*
 * Host micro-benchmark: FreqShifter (FreqShifter.h) at block size 32: the
 * HilbertTransformer alone, the shifter's mode output, up and down both,
 * with feedback, and with a shift per sample; against an inline gain
 * multiply and a sinf/cosf oscillator per sample for scale. Prints ns per
 * sample and, on x86-64, TSC cycles per sample (the TSC counts at its
 * nominal rate, not the core clock, so treat the cycles as a scaled ns
 * figure). Relative figures for one machine only: device CPU comes from
 * HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/FreqShifterBench.cpp \
 *     -o /tmp/FreqShifterBench && /tmp/FreqShifterBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "FreqShifter.h"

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

// the best of five runs of SAMPLES samples of block(in, out, aux), per
// sample, on a 1 kHz tone that repeats every 3 blocks
template<class F>
static Cost perSample(F block){
  static float in[3][BLOCK], out[BLOCK], aux[BLOCK];
  for(size_t b = 0; b < 3; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      in[b][i] = 0.5f * sinf(2 * (float)M_PI * (b * BLOCK + i) / 48.0f);
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    uint64_t t0 = ticks();
    for(long i = 0, b = 0; i < SAMPLES; i += BLOCK, b = b == 2 ? 0 : b + 1){
      block(in[b], out, aux);
      sink = out[0] + aux[0];
    }
    uint64_t t1 = ticks();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    best.ns = dt.count() / SAMPLES < best.ns ? dt.count() / SAMPLES : best.ns;
    best.cycles = (double)(t1 - t0) / SAMPLES < best.cycles ? (double)(t1 - t0) / SAMPLES : best.cycles;
  }
  return best;
}

int main(){
  HilbertTransformer* hilbert = HilbertTransformer::create();
  FreqShifter* mono = FreqShifter::create(SR);
  FreqShifter* both = FreqShifter::create(SR);
  FreqShifter* fb = FreqShifter::create(SR);
  FreqShifter* swept = FreqShifter::create(SR);
  mono->setShift(137.5f);
  both->setShift(137.5f);
  fb->setShift(137.5f);
  fb->setFeedback(0.6f);
  static float shift[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    shift[i] = 100 + 2.0f * i;

  auto gain = [](float* in, float* out, float*){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = 0.7f * in[i];
  };
  static float ph = 0;
  auto naive = [](float* in, float* out, float* aux){
    for(size_t i = 0; i < BLOCK; ++i){
      out[i] = in[i] * cosf(ph);
      aux[i] = in[i] * sinf(ph);
      ph += 0.018f;
      ph = ph > 6.2831853f ? ph - 6.2831853f : ph;
    }
  };
  auto hil = [hilbert](float* in, float* out, float* aux){
    hilbert->process(in, out, aux, BLOCK);
  };
  auto shiftMono = [mono](float* in, float* out, float*){
    mono->process(in, out, BLOCK);
  };
  auto shiftBoth = [both](float* in, float* out, float* aux){
    both->process(in, out, aux, BLOCK);
  };
  auto shiftFb = [fb](float* in, float* out, float*){
    fb->process(in, out, BLOCK);
  };
  auto shiftSwept = [swept](float* in, float* out, float*){
    swept->processWithShift(in, out, shift, BLOCK);
  };

  struct { const char* name; Cost c; } rows[] = {
    {"gain multiply, inline", perSample(gain)},
    {"sinf/cosf ring mod, inline", perSample(naive)},
    {"HilbertTransformer", perSample(hil)},
    {"FreqShifter, mode out", perSample(shiftMono)},
    {"FreqShifter, up and down", perSample(shiftBoth)},
    {"FreqShifter, feedback", perSample(shiftFb)},
    {"FreqShifter, shift per sample", perSample(shiftSwept)},
  };
  printf("%-34s %10s %12s\n", "frequency shifter (block 32)", "ns/sample", "TSC/sample");
  for(auto& r : rows)
    printf("%-34s %10.3f %12.2f\n", r.name, r.c.ns, r.c.cycles);

  HilbertTransformer::destroy(hilbert);
  FreqShifter::destroy(mono);
  FreqShifter::destroy(both);
  FreqShifter::destroy(fb);
  FreqShifter::destroy(swept);
  return 0;
}
