/*
 * Host micro-benchmark: MipWavetable (MipWavetable.h) at block size 32, a
 * 64-frame bank of 256-sample frames (WaveEdit's layout) and a one-frame
 * 2048-sample saw, at 110 Hz, 440 Hz and 4 kHz: on a frame, scanning (the
 * position ramped every block), and with through-zero FM; against the
 * library's WavetableOscillator (truncating, no mips) and its linear
 * InterpolatingWavetableOscillator on the same 2048-sample saw. Also the
 * cost of building one frame's tables, at once and in steps (beginFrame(),
 * buildStep()) with each step's worst case.
 * Prints ns and timestamp counter cycles (x86 only; the TSC runs at the
 * nominal clock, not the boosted one) per sample. Relative figures for one
 * machine only: device CPU comes from HIL. The best of 25 short runs, to
 * ride out a loaded host.
 *
 * Build and run from the OwlProgram directory, at the device build's -O3:
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibSource -ISource \
 *     -ILibraries Tools/bench/MipWavetableBench.cpp -o /tmp/MipWavetableBench && /tmp/MipWavetableBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "MipWavetable.h"
#include "WavetableOscillator.h"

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
  static float saw[2048];
  for(size_t i = 0; i < 2048; ++i)
    saw[i] = 2.0f * i / 2048 - 1;
  MipWavetable* wb = MipWavetable::create(FloatArray(bank, 64 * 256), 256, SR);
  MipWavetable* ws = MipWavetable::create(FloatArray(saw, 2048), 2048, SR);
  const char* modes[] = {"frame", "scan", "TZFM"};
  const float freqs[] = {110, 440, 4000};
  printf("%-18s %-6s %-6s %10s %12s\n", "oscillator", "mode", "Hz", "ns/smp", "cycles/smp");
  for(float f : freqs)
    for(int b = 0; b < 2; ++b)
      for(int m = 0; m < 3; ++m){
        MipWavetable* osc = b ? ws : wb;
        if(b && m == 1)
          continue; // one frame: nothing to scan
        osc->setFrequency(f);
        osc->setPosition(0.4f);
        osc->reset();
        long k = 0;
        Cost c = best(samples, [&]{
          for(long i = 0; i < samples; i += BLOCK){
            if(m == 1)
              osc->setPosition(0.5f + 0.5f * sinf(++k * 0.001f));
            if(m == 2)
              osc->generate(FloatArray(out, BLOCK), FloatArray(fm, BLOCK));
            else
              osc->generate(FloatArray(out, BLOCK));
            sink = out[0];
          }
        });
        printf("%-18s %-6s %-6.0f %10.3f %12.2f\n", b ? "Mip saw 2048" : "Mip bank 64x256", modes[m], f, c.ns, c.cycles);
      }
  for(float f : freqs){
    WavetableOscillator osc(SR, FloatArray(saw, 2048));
    osc.setFrequency(f);
    Cost c = best(samples, [&]{
      for(long i = 0; i < samples; i += BLOCK){
        osc.generate(FloatArray(out, BLOCK));
        sink = out[0];
      }
    });
    printf("%-18s %-6s %-6.0f %10.3f %12.2f\n", "Wavetable", "frame", f, c.ns, c.cycles);
    InterpolatingWavetableOscillator<LINEAR_INTERPOLATION> iosc(SR, FloatArray(saw, 2048));
    iosc.setFrequency(f);
    c = best(samples, [&]{
      for(long i = 0; i < samples; i += BLOCK){
        iosc.generate(FloatArray(out, BLOCK));
        sink = out[0];
      }
    });
    printf("%-18s %-6s %-6.0f %10.3f %12.2f\n", "InterpWavetable", "frame", f, c.ns, c.cycles);
  }
  // table building, per frame
  Cost c = best(64, [&]{
    wb->load(FloatArray(bank, 64 * 256), 256);
  }, 5);
  printf("build, 256-sample frame (8 levels): %.1f us, %.0f cycles\n", c.ns / 1000, c.cycles);
  c = best(1, [&]{
    ws->setFrame(0, saw, 2048);
  }, 5);
  printf("build, 2048-sample frame (11 levels): %.1f us, %.0f cycles\n", c.ns / 1000, c.cycles);
  // the same 256-sample frames built in steps: the whole frame, and its
  // costliest step, the bound on what one block takes
  for(size_t points : {256, 128, 64}){
    size_t steps = wb->getBuildSteps(points);
    c = best(64, [&]{
      for(size_t f = 0; f < 64; ++f){
        wb->beginFrame(f, bank + f * 256, 256, points);
        while(wb->buildStep());
      }
    }, 5);
    // each step's fewest cycles over the frames and runs, then the largest
    double worst = 0;
#ifdef HAVE_TSC
    double each[64];
    for(size_t i = 0; i < steps; ++i)
      each[i] = 1e30;
    for(int rep = 0; rep < 5; ++rep)
      for(size_t f = 0; f < 64; ++f){
        wb->beginFrame(f, bank + f * 256, 256, points);
        for(size_t i = 0; i < steps; ++i){
          unsigned long long t0 = __rdtsc();
          wb->buildStep();
          each[i] = min(each[i], (double)(__rdtsc() - t0));
        }
      }
    for(size_t i = 0; i < steps; ++i)
      worst = max(worst, each[i]);
#endif
    printf("steps, 256-sample frame at %zu points: %zu steps, %.1f us a frame, %.0f cycles; costliest step %.0f cycles\n",
           points, steps, c.ns / 1000, c.cycles, worst);
  }
  MipWavetable::destroy(wb);
  MipWavetable::destroy(ws);
  return 0;
}
