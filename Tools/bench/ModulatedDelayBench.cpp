/*
 * Host micro-benchmark: ModulatedDelay by interpolator and LFO shape, and
 * during a stride move, against a plain ramped DelayLine read (the same
 * block-32 process with a fixed linear sweep and no LFO or limiter). Prints
 * ns and cycles per sample at block 32, delay 480 +- 24 samples at 2 Hz.
 * Cycles are the x86 time-stamp counter's (nominal clock, not the core's
 * boosted one); elsewhere the column is 0. Relative figures for one
 * machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -include stddef.h Tools/bench/ModulatedDelayBench.cpp \
 *     -o /tmp/ModulatedDelayBench && /tmp/ModulatedDelayBench
 */
#include <stdio.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
static unsigned long long cycles(){ return __rdtsc(); }
#else
static unsigned long long cycles(){ return 0; }
#endif
#include "ModulatedDelay.h"

static const int BLOCK = 32;
static const long SAMPLES = 1L << 21;
static const float SR = 48000;

static volatile float sink;

struct Cost {
  double ns, cycles;
};

/** The best of 5 runs, so other load on the machine counts less */
template<class F>
static Cost measure(F block){
  float in[BLOCK], out[BLOCK];
  for(int i = 0; i < BLOCK; ++i)
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
  for(long k = 0; k < SAMPLES / BLOCK / 8; ++k) // warm up
    block(in, out, k);
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto t0 = std::chrono::steady_clock::now();
    unsigned long long c0 = cycles();
    for(long k = 0; k < SAMPLES / BLOCK; ++k){
      block(in, out, k);
      sink = out[k % BLOCK];
    }
    unsigned long long c1 = cycles();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - t0;
    if(dt.count() / SAMPLES < best.ns)
      best = {dt.count() / SAMPLES, (double)(c1 - c0) / SAMPLES};
  }
  return best;
}

static void row(const char* name, Cost c){
  printf("%-40s %9.2f %9.1f\n", name, c.ns, c.cycles);
}

template<InterpolationMethod im>
static void plain(const char* name){
  DelayLine<im>* line = DelayLine<im>::create(1024);
  row(name, measure([line](float* in, float* out, long k){
    float b = 480 + (k & 63) * 0.375f;
    line->process(in, out, BLOCK, DelayTime(b), DelayTime(b + 0.375f));
  }));
  DelayLine<im>::destroy(line);
}

template<InterpolationMethod im>
static void modulated(const char* name, ModulationShape shape){
  ModulatedDelay<im>* md = ModulatedDelay<im>::create(1024, SR, 1);
  md->reset(DelayTime(480.0f));
  md->setShape(shape);
  md->setDepth(24);
  md->setRate(2);
  row(name, measure([md](float* in, float* out, long){
    md->process(in, out, BLOCK);
  }));
  ModulatedDelay<im>::destroy(md);
}

/** Always moving: a new target, 200 samples away, at the end of every move */
template<InterpolationMethod im>
static void striding(const char* name){
  ModulatedDelay<im>* md = ModulatedDelay<im>::create(1024, SR, 1);
  md->reset(DelayTime(480.0f));
  md->setDepth(24);
  md->setRate(2);
  md->setStride(16, 0.05f);
  row(name, measure([md](float* in, float* out, long k){
    if(!md->isMoving())
      md->setDelay(DelayTime(k & 1 ? 680.0f : 480.0f));
    md->process(in, out, BLOCK);
  }));
  ModulatedDelay<im>::destroy(md);
}

int main(){
  printf("%-40s %9s %9s\n", "block 32, 480 +- 24 samples at 2 Hz", "ns", "cycles");
  plain<LINEAR_INTERPOLATION>("DelayLine ramped read, linear");
  plain<HERMITE_INTERPOLATION>("DelayLine ramped read, Hermite");
  modulated<NO_INTERPOLATION>("ModulatedDelay integer, sine", MOD_SINE);
  modulated<LINEAR_INTERPOLATION>("ModulatedDelay linear, sine", MOD_SINE);
  modulated<HERMITE_INTERPOLATION>("ModulatedDelay Hermite, sine", MOD_SINE);
  modulated<LAGRANGE3_INTERPOLATION>("ModulatedDelay Lagrange-3, sine", MOD_SINE);
  modulated<THIRAN_INTERPOLATION>("ModulatedDelay Thiran, sine", MOD_SINE);
  modulated<HERMITE_INTERPOLATION>("ModulatedDelay Hermite, triangle", MOD_TRIANGLE);
  modulated<HERMITE_INTERPOLATION>("ModulatedDelay Hermite, random", MOD_RANDOM);
  striding<LINEAR_INTERPOLATION>("ModulatedDelay linear, stride move");
  striding<HERMITE_INTERPOLATION>("ModulatedDelay Hermite, stride move");
  return 0;
}
