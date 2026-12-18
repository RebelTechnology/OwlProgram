/*
 * Host micro-benchmark: a RateChanger round trip (down(), an identity tank,
 * up()) at the ratios R1 and X3 use, with 32 and 16-tap prototypes,
 * down() on its own (up() costs the difference), and a stereo tank's two
 * outputs: one down() and two up() channels against a RateChanger per
 * output, each running its own down(). Prints ns and cycles per
 * fs sample at block 32. Cycles are the x86 time-stamp counter's (nominal
 * clock, not the core's boosted one); elsewhere the column is 0. Relative
 * figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -include stddef.h Tools/bench/RateChangerBench.cpp \
 *     -o /tmp/RateChangerBench && /tmp/RateChangerBench
 */
#include <stdio.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
static unsigned long long cycles(){ return __rdtsc(); }
#else
static unsigned long long cycles(){ return 0; }
#endif
#include "RateChanger.h"

static const int BLOCK = 32;
static const long SAMPLES = 1L << 21;

static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost perSample(F f){
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    unsigned long long c0 = cycles();
    for(long i = 0; i < SAMPLES; i += BLOCK)
      f();
    unsigned long long c1 = cycles();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    if(dt.count() / SAMPLES < best.ns)
      best = {dt.count() / SAMPLES, (double)(c1 - c0) / SAMPLES};
  }
  return best;
}

static float buf[BLOCK], buf2[BLOCK], internal[BLOCK], internal2[BLOCK];

static void fill(){
  for(int n = 0; n < BLOCK; ++n)
    buf[n] = (float)((n * 7) % 13) / 13.0f - 0.5f;
}

static void print(const char* name, Cost c){
  printf("%-44s %9.2f %9.1f\n", name, c.ns, c.cycles);
}

enum Part { ROUND_TRIP, DOWN };

static void row(const char* name, float ratio, size_t taps, Part part = ROUND_TRIP){
  RateChanger* rc = RateChanger::create(BLOCK, 0.25f, taps);
  rc->setRatio(ratio);
  rc->reset();
  fill();
  size_t m = rc->down(buf, internal, BLOCK);
  rc->up(internal, m, buf, BLOCK);
  print(name, perSample([&]{
    size_t k = rc->down(buf, internal, BLOCK);
    if(part == ROUND_TRIP)
      rc->up(internal, k, buf, BLOCK);
    sink = buf[0];
  }));
  RateChanger::destroy(rc);
}

static void stereo(const char* name, float ratio, bool shared){
  RateChanger* a = RateChanger::create(BLOCK, 0.25f, RateChanger::default_taps,
                                       RateChanger::default_stopband, shared ? 2 : 1);
  RateChanger* b = shared ? a : RateChanger::create(BLOCK, 0.25f);
  a->setRatio(ratio);
  b->setRatio(ratio);
  a->reset();
  b->reset();
  fill();
  print(name, perSample([&]{
    size_t k = a->down(buf, internal, BLOCK);
    if(!shared)
      b->down(buf, internal2, BLOCK);
    memcpy(internal2, internal, k*sizeof(float));
    a->up(internal, k, buf2, BLOCK, 0);
    b->up(internal2, k, buf2, BLOCK, shared ? 1 : 0);
    sink = buf2[0];
  }));
  if(!shared)
    RateChanger::destroy(b);
  RateChanger::destroy(a);
}

int main(){
  printf("%-44s %9s %9s\n", "rate changer (block 32), per fs sample", "ns", "cycles");
  row("round trip, ratio 1, 32 taps", 1.0f, 32);
  row("round trip, ratio 2/3, 32 taps", 2.0f/3, 32);
  row("round trip, ratio 29.76/48, 32 taps", RateChanger::era_rate/48000, 32);
  row("round trip, ratio 1/2, 32 taps", 0.5f, 32);
  row("round trip, ratio 1/4, 32 taps", 0.25f, 32);
  row("round trip, ratio 29.76/48, 16 taps", RateChanger::era_rate/48000, 16);
  row("round trip, ratio 1/2, 16 taps", 0.5f, 16);
  row("down only, ratio 29.76/48, 32 taps", RateChanger::era_rate/48000, 32, DOWN);
  row("down only, ratio 1/2, 32 taps", 0.5f, 32, DOWN);
  stereo("stereo, 2 channels, ratio 29.76/48", RateChanger::era_rate/48000, true);
  stereo("stereo, 2 RateChangers, ratio 29.76/48", RateChanger::era_rate/48000, false);
  return 0;
}
