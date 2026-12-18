/*
 * Host micro-benchmark: AdditiveBank (AdditiveBank.h) at block size 32 and
 * 128, for 16 to 256 partials: steady (fixed pitch and amplitudes), gliding
 * (a new fundamental every block: every partial retuned), ramping (new
 * amplitudes every block) and on analysis envelopes (ratio and amplitude
 * interpolated every block). Prints ns and timestamp counter cycles (x86
 * only; the TSC runs at the nominal clock, not the boosted one) per partial
 * per sample, and per sample for the whole bank. Relative figures for one
 * machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/AdditiveBankBench.cpp -o /tmp/AdditiveBankBench && /tmp/AdditiveBankBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "AdditiveBank.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(long count, F f){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
#ifdef HAVE_TSC
    unsigned long long t0 = __rdtsc();
#endif
    f();
#ifdef HAVE_TSC
    double cy = (double)(__rdtsc() - t0) / count;
#else
    double cy = 0;
#endif
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    if(dt.count() / count < c.ns){
      c.ns = dt.count() / count;
      c.cycles = cy;
    }
  }
  return c;
}

int main(){
  const size_t counts[] = {16, 64, 256};
  const size_t blocks[] = {32, 128};
  const char* modes[] = {"steady", "gliding", "ramping", "analysis"};
  printf("%-9s %-6s %-9s %14s %18s %12s\n", "partials", "block", "mode",
         "ns/part/smp", "cycles/part/smp", "ns/smp");
  for(size_t block : blocks){
    float out[128];
    for(size_t np : counts){
      // 40 Hz with np harmonics: all below Nyquist up to 256 x 40 = 10.2 kHz
      AdditiveBank* bank = AdditiveBank::create(SR, np);
      bank->setHarmonics(np, 0.0001f);
      for(size_t k = 0; k < np; ++k)
        bank->setAmplitude(k, 0.5f / (k + 1));
      bank->setFrequency(40);
      // an analysis of np partials with 64 breakpoints each over 2 s
      const size_t pts = 64;
      float* analysis = new float[1 + np + 3 * pts * np];
      analysis[0] = (float)np;
      for(size_t k = 0; k < np; ++k){
        analysis[1 + k] = (float)pts;
        float* e = analysis + 1 + np + 3 * pts * k;
        for(size_t i = 0; i < pts; ++i){
          e[3 * i] = 2.0f * i / pts;
          e[3 * i + 1] = (k + 1) * (1 + 0.001f * (i & 1));
          e[3 * i + 2] = 0.5f / (k + 1) * (i & 1 ? 1 : 0.8f);
        }
      }
      const long samples = (long)(4e7 / np) / block * block;
      for(int mode = 0; mode < 4; ++mode){
        if(mode == 3)
          bank->loadAnalysis(analysis, 1 + np + 3 * pts * np);
        else
          bank->clearAnalysis();
        bank->setPartialCount(np);
        bank->reset();
        Cost c = best(samples * np, [&, k = 0L]() mutable {
          for(long i = 0; i < samples; i += block){
            if(mode == 1)
              bank->setFrequency(k++ & 1 ? 40.0f : 40.5f);
            else if(mode == 2)
              bank->setAmplitude(0, k++ & 1 ? 0.5f : 0.4f);
            else if(mode == 3 && (k++ & 1023) == 0)
              bank->trigger();
            bank->generate(FloatArray(out, block));
            sink = out[0];
          }
        });
        printf("%-9zu %-6zu %-9s %14.3f %18.2f %12.1f\n", np, block, modes[mode],
               c.ns, c.cycles, c.ns * np);
      }
      delete[] analysis;
      AdditiveBank::destroy(bank);
    }
  }
  return 0;
}
