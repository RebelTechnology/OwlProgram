/*
 * Host micro-benchmark: VelvetNoise and DarkVelvet (VelvetNoise.h) at block
 * size 32, mono and stereo, for the sequences the designs use: VN15 (10 ms,
 * 1500 pulses/s, the FDN input/output filter), an 80 ms early-reflection
 * sequence at 1000/s, and 300 ms tails at 1500/s. Prints pulses per output,
 * ns and timestamp counter cycles (x86 only; the TSC runs at the nominal
 * clock, not the boosted one) per sample, cycles per pulse, the cost of one
 * configure() while running (the change is drawn later, in process()), of
 * drawing the whole table at once (configure() and settle(): what a setter
 * cost when it drew the table itself), and the largest block while a
 * running change is drawn and applied, against a plain block's cycles
 * (block cyc). The fading rows run the 300 ms tails inside a table fade
 * (setFadeLength()) throughout, both tables read from the one line: their
 * pulses are both tables', against the two instances a design would run
 * otherwise. Relative figures for one machine only: device CPU comes from
 * HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/VelvetNoiseBench.cpp -o /tmp/VelvetNoiseBench && /tmp/VelvetNoiseBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "VelvetNoise.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 10;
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

template<class V>
static void run(const char* name, float length, float density, float t60, size_t outputs){
  V* v = V::create(SR, length, density, outputs);
  v->configure(density, length, t60);
  static float in[BLOCK], left[BLOCK], right[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
  Cost c = best(SAMPLES, [&]{
    for(long i = 0; i < SAMPLES; i += BLOCK){
      if(outputs > 1)
        v->process(in, left, right, BLOCK);
      else
        v->process(in, left, BLOCK);
      sink = left[0];
    }
  });
  const int reps = 50;
  Cost drawn = best(reps, [&]{
    for(int r = 0; r < reps; ++r){
      v->configure(density, length, t60 * (1 + r * 1e-3f));
      v->settle();
    }
  });
  Cost setter = best(reps, [&]{
    for(int r = 0; r < reps; ++r){
      v->configure(density, length, t60 * (1 + r * 1e-3f));
      sink = (float)v->isChanging();
    }
  });
  v->settle();
  // the largest block from a running change to its table playing alone
  double worst = 0, plain = 1e30;
#ifdef HAVE_TSC
  for(int rep = 0; rep < 5; ++rep){
    for(int b = 0; b < 8; ++b){
      unsigned long long t0 = __rdtsc();
      v->process(in, left, right, BLOCK);
      plain = min(plain, (double)(__rdtsc() - t0));
    }
    v->setT60(t60 * (1.1f + 0.1f * rep));
    double blockWorst = 0;
    while(v->isChanging()){
      unsigned long long t0 = __rdtsc();
      v->process(in, left, right, BLOCK);
      blockWorst = max(blockWorst, (double)(__rdtsc() - t0));
    }
    worst = rep ? min(worst, blockWorst) : blockWorst;
  }
#endif
  size_t pulses = v->getPulseCount();
  printf("%-32s %4zu %7zu %10.2f %10.1f %8.2f %9.0f %9.0f %9.0f %9.0f\n", name, outputs, pulses,
         c.ns, c.cycles, c.cycles / (pulses * outputs), setter.cycles, drawn.cycles, plain, worst);
  V::destroy(v);
}

/** As run(), every sample inside a fade from one T60 to another (one table change) */
template<class V>
static void runFade(const char* name, float length, float density, float t60, size_t outputs){
  V* v = V::create(SR, length, density, outputs);
  v->configure(density, length, t60);
  v->setFadeLength(SAMPLES + BLOCK, XFADE_EQUAL_GAIN);
  static float in[BLOCK], left[BLOCK], right[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
  int flip = 0;
  Cost c = best(SAMPLES, [&]{
    v->clear();
    v->setT60(t60 * (1 + 0.1f * (++flip & 1)));
    for(long i = 0; i < SAMPLES; i += BLOCK){
      if(outputs > 1)
        v->process(in, left, right, BLOCK);
      else
        v->process(in, left, BLOCK);
      sink = left[0];
    }
  });
  size_t pulses = v->getPulseCount();
  printf("%-32s %4zu %7zu %10.2f %10.1f %8.2f %9s %9s %9s %9s\n", name, outputs, 2 * pulses,
         c.ns, c.cycles, c.cycles / (2 * pulses * outputs), "-", "-", "-", "-");
  V::destroy(v);
}

int main(){
  printf("block %zu\n%-32s %4s %7s %10s %10s %8s %9s %9s %9s %9s\n", BLOCK, "sequence", "outs",
         "pulses", "ns/sample", "cyc/sample", "cyc/pulse", "setter", "draw", "block cyc", "change");
  run<VelvetNoise>("VelvetNoise VN15 10ms 1500/s", 0.01f, 1500, INFINITY, 1);
  run<VelvetNoise>("VelvetNoise ER 80ms 1000/s", 0.08f, 1000, 0.3f, 1);
  run<VelvetNoise>("VelvetNoise ER 80ms 1000/s", 0.08f, 1000, 0.3f, 2);
  run<VelvetNoise>("VelvetNoise tail 300ms 1500/s", 0.3f, 1500, 0.5f, 1);
  run<VelvetNoise>("VelvetNoise tail 300ms 1500/s", 0.3f, 1500, 0.5f, 2);
  run<DarkVelvet>("DarkVelvet ER 80ms 1000/s", 0.08f, 1000, 0.3f, 1);
  run<DarkVelvet>("DarkVelvet tail 300ms 1500/s", 0.3f, 1500, 0.5f, 1);
  run<DarkVelvet>("DarkVelvet tail 300ms 1500/s", 0.3f, 1500, 0.5f, 2);
  runFade<VelvetNoise>("VelvetNoise tail 300ms fading", 0.3f, 1500, 0.5f, 1);
  runFade<VelvetNoise>("VelvetNoise tail 300ms fading", 0.3f, 1500, 0.5f, 2);
  runFade<DarkVelvet>("DarkVelvet tail 300ms fading", 0.3f, 1500, 0.5f, 1);
  runFade<DarkVelvet>("DarkVelvet tail 300ms fading", 0.3f, 1500, 0.5f, 2);
  return 0;
}
