/*
 * Host micro-benchmark: BlepOsc (BlepOsc.h) at block size 32, each waveform
 * at each quality, free running, with hard sync and with through-zero FM,
 * at 440 Hz and 4 kHz (more events per sample), against the stmlib core
 * PolyBlepOscillator wraps (its block renderer, saw and square).
 * Prints ns and timestamp counter cycles (x86 only; the TSC runs at the
 * nominal clock, not the boosted one) per sample. Relative figures for one
 * machine only: device CPU comes from HIL. The best of 25 short runs, to
 * ride out a loaded host.
 *
 * Build and run from the OwlProgram directory, at the device build's -O3
 * (Platforms/arm.mk; at Platforms/host.mk's -Os the specialised loops are not inlined
 * and cost about twice as much):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibSource -ISource \
 *     -ILibraries Tools/bench/BlepOscBench.cpp -o /tmp/BlepOscBench && /tmp/BlepOscBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "BlepOsc.h"
#include "polyblep/dsp/oscillator.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(long count, F f){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < 25; ++rep){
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
  const long samples = 480000 / BLOCK * BLOCK;
  float out[BLOCK], fm[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    fm[i] = 2 * sinf(2 * float(M_PI) * i / BLOCK);
  const char* waves[] = {"saw", "pulse", "triangle"};
  const char* qualities[] = {"naive", "2-point", "4-point"};
  const char* modes[] = {"free", "hard sync", "TZFM"};
  const float freqs[] = {440, 4000};
  printf("%-9s %-8s %-10s %-6s %10s %12s\n", "waveform", "quality", "mode", "Hz", "ns/smp", "cycles/smp");
  for(float f : freqs)
    for(int w = 0; w < 3; ++w)
      for(int q = 0; q < 3; ++q)
        for(int m = 0; m < 3; ++m){
          BlepOsc* osc = BlepOsc::create(f, SR);
          osc->setWaveform((BlepOsc::Waveform)w);
          osc->setQuality((BlepOsc::Quality)q);
          osc->setPulseWidth(0.3f);
          if(m == 1){
            osc->setSyncMode(BlepOsc::SYNC_HARD);
            osc->setSyncFrequency(f / 2.37f);
          }
          Cost c = best(samples, [&]{
            for(long i = 0; i < samples; i += BLOCK){
              if(m == 2)
                osc->generate(FloatArray(out, BLOCK), FloatArray(fm, BLOCK));
              else
                osc->generate(FloatArray(out, BLOCK));
              sink = out[0];
            }
          });
          printf("%-9s %-8s %-10s %-6.0f %10.3f %12.2f\n", waves[w], qualities[q], modes[m], f, c.ns, c.cycles);
          BlepOsc::destroy(osc);
        }
  for(float f : freqs){
    const float shapes[] = {0, 1};
    for(float shape : shapes){
      stmlib::Oscillator osc;
      osc.Init();
      Cost c = best(samples, [&]{
        for(long i = 0; i < samples; i += BLOCK){
          osc.Render<true>(f / SR, 0.3f, shape, out, BLOCK);
          sink = out[0];
        }
      });
      printf("%-9s %-8s %-10s %-6.0f %10.3f %12.2f\n", shape ? "pulse" : "saw", "stmlib", "free", f, c.ns, c.cycles);
    }
  }
  return 0;
}
