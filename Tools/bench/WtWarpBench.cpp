/*
 * Host micro-benchmark: WtWarp (WtWarp.h) at block size 32 on a 64-frame
 * bank of 256-sample frames (WaveEdit's layout), each mode at a mid amount
 * with the position ramped every block, at 110 Hz, 440 Hz and 4 kHz, and
 * BEND with through-zero FM; against the bank played by MipWavetable itself
 * (scanning, as MipWavetableBench's "scan").
 * Prints ns and timestamp counter cycles (x86 only; the TSC runs at the
 * nominal clock, not the boosted one) per sample. Relative figures for one
 * machine only: device CPU comes from HIL. The best of 25 short runs, to
 * ride out a loaded host.
 *
 * Build and run from the OwlProgram directory, at the device build's -O3:
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibSource -ISource \
 *     -ILibraries Tools/bench/WtWarpBench.cpp -o /tmp/WtWarpBench && /tmp/WtWarpBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "WtWarp.h"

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
static Cost best(long count, F f, int reps = 25){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < reps; ++rep){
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
  static float bank[64 * 256];
  for(size_t f = 0; f < 64; ++f)
    for(size_t i = 0; i < 256; ++i){
      float t = 2 * float(M_PI) * i / 256;
      bank[f * 256 + i] = sinf(t) + (f / 63.0f) * 0.5f * sinf(7 * t) + 0.2f * sinf((1 + f % 9) * t);
    }
  MipWavetable* wb = MipWavetable::create(FloatArray(bank, 64 * 256), 256, SR);
  WtWarp* osc = WtWarp::create(wb);
  const char* names[] = {"BEND", "FORMANT", "SPECTRAL", "SYNC", "BEND TZFM"};
  const float amounts[] = {0.6f, 0.5f, 0.3f, 0.5f, 0.6f};
  const float freqs[] = {110, 440, 4000};
  printf("%-18s %-6s %10s %12s\n", "oscillator", "Hz", "ns/smp", "cycles/smp");
  for(float f : freqs){
    wb->setFrequency(f);
    wb->reset();
    long k = 0;
    Cost c = best(samples, [&]{
      for(long i = 0; i < samples; i += BLOCK){
        wb->setPosition(0.5f + 0.5f * sinf(++k * 0.001f));
        wb->generate(FloatArray(out, BLOCK));
        sink = out[0];
      }
    });
    printf("%-18s %-6.0f %10.3f %12.2f\n", "MipWavetable scan", f, c.ns, c.cycles);
    for(int m = 0; m < 5; ++m){
      osc->setMode((WtWarp::Mode)(m == 4 ? 0 : m));
      osc->setAmount(amounts[m]);
      osc->setFrequency(f);
      osc->reset();
      k = 0;
      c = best(samples, [&]{
        for(long i = 0; i < samples; i += BLOCK){
          osc->setPosition(0.5f + 0.5f * sinf(++k * 0.001f));
          if(m == 4)
            osc->generate(FloatArray(out, BLOCK), FloatArray(fm, BLOCK));
          else
            osc->generate(FloatArray(out, BLOCK));
          sink = out[0];
        }
      });
      printf("WtWarp %-11s %-6.0f %10.3f %12.2f\n", names[m], f, c.ns, c.cycles);
    }
  }
  WtWarp::destroy(osc);
  MipWavetable::destroy(wb);
  return 0;
}
