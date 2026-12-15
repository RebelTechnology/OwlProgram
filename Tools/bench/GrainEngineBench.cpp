/*
 * Host micro-benchmark: GrainEngine (GrainEngine.h) at block size 32 on a
 * 2 s buffer, with the pool held full (16, 32 and 64 grains of 100 ms at
 * ten times the density the pool holds, so every grain plays its whole
 * length), mono and stereo, frozen and recording, at pitch 1 and scattered
 * over +-7 semitones with reverse; and a sparse cloud (20 grains/s of
 * 20 ms) for the per-onset cost.
 * Prints ns and timestamp counter cycles (x86 only; the TSC runs at the
 * nominal clock, not the boosted one) per sample and per grain-sample (the
 * per-sample figure over the mean grains sounding). Relative figures for
 * one machine only: device CPU comes from HIL. The best of 25 short runs,
 * to ride out a loaded host.
 *
 * Build and run from the OwlProgram directory, at the device build's -O3:
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibSource -ISource \
 *     -ILibraries Tools/bench/GrainEngineBench.cpp -o /tmp/GrainEngineBench && /tmp/GrainEngineBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "GrainEngine.h"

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

struct Case {
  const char* name;
  size_t pool;
  float density, duration;
  bool stereo, recording, scatter;
};

int main(){
  const long samples = 96000 / BLOCK * BLOCK;
  static float in[BLOCK], left[BLOCK], right[BLOCK];
  static float data[96000];
  FloatArray source(data, 96000);
  for(size_t i = 0; i < 96000; ++i)
    source[i] = sinf(2 * float(M_PI) * 220 * i / SR) + 0.3f * sinf(2 * float(M_PI) * 1730 * i / SR);
  const Case cases[] = {
    {"16 mono", 16, 1600, 0.1f, false, false, false},
    {"32 mono", 32, 3200, 0.1f, false, false, false},
    {"64 mono", 64, 6400, 0.1f, false, false, false},
    {"64 stereo", 64, 6400, 0.1f, true, false, false},
    {"64 stereo scatter", 64, 6400, 0.1f, true, false, true},
    {"64 stereo record", 64, 6400, 0.1f, true, true, true},
    {"sparse 20/s stereo", 64, 20, 0.02f, true, false, true},
  };
  printf("%-20s %8s %10s %12s %12s %14s\n", "case", "grains", "ns/smp", "cycles/smp",
         "ns/grain", "cycles/grain");
  for(const Case& c : cases){
    GrainEngine* g = GrainEngine::create(SR, 96000, c.pool, 1);
    g->load(source);
    g->setRecording(c.recording);
    g->setDensity(c.density);
    g->setDuration(c.duration);
    g->setJitter(0.5f);
    g->setPosition(0.4f);
    g->setPositionScatter(0.3f);
    g->setSpread(0.5f);
    if(c.scatter){
      g->setPitchScatter(7);
      g->setReverse(0.3f);
      g->setDurationScatter(0.3f);
    }
    // warm up to a full pool, then count the grains sounding a block
    double sounding = 0;
    long blocks = 0;
    for(long i = 0; i < 9600; i += BLOCK)
      g->generate(FloatArray(left, BLOCK));
    for(long i = 0; i < samples; i += BLOCK){
      if(c.recording)
        g->process(FloatArray(in, BLOCK), FloatArray(left, BLOCK), FloatArray(right, BLOCK));
      else if(c.stereo)
        g->generate(FloatArray(left, BLOCK), FloatArray(right, BLOCK));
      else
        g->generate(FloatArray(left, BLOCK));
      sounding += g->getActiveCount();
      ++blocks;
    }
    sounding /= blocks;
    Cost cost = best(samples, [&]{
      for(long i = 0; i < samples; i += BLOCK){
        if(c.recording){
          for(size_t k = 0; k < BLOCK; ++k)
            in[k] = source[(i + k) % 96000];
          g->process(FloatArray(in, BLOCK), FloatArray(left, BLOCK), FloatArray(right, BLOCK));
        }else if(c.stereo){
          g->generate(FloatArray(left, BLOCK), FloatArray(right, BLOCK));
        }else{
          g->generate(FloatArray(left, BLOCK));
        }
        sink = left[0];
      }
    });
    printf("%-20s %8.2f %10.3f %12.2f %12.3f %14.2f\n", c.name, sounding, cost.ns, cost.cycles,
           cost.ns / sounding, cost.cycles / sounding);
    GrainEngine::destroy(g);
  }
  return 0;
}
