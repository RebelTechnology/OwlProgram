/*
 * Host micro-benchmark: PitchShifter layouts (2 heads with full and short
 * crossfades, 3 and 4 heads), interpolations and shifts, plain and with
 * pitch-synchronous jumps, against one ramped DelayLine read (a single
 * moving head with no gains). Prints ns and cycles per sample at block 32
 * with a grain of 2400 (50 ms). The synchronous search runs all at once in
 * the block of each jump: its rows also give its cost per jump (the extra
 * time over the plain layout's, times the samples between jumps) and that
 * cost spread over one block. Cycles are the x86
 * time-stamp counter's (nominal clock, not the core's boosted one);
 * elsewhere the column is 0. Relative figures for one machine only: device
 * CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (compile.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -include stddef.h Tools/bench/PitchShifterBench.cpp \
 *     -o /tmp/PitchShifterBench && /tmp/PitchShifterBench
 */
#include <stdio.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
static unsigned long long cycles(){ return __rdtsc(); }
#else
static unsigned long long cycles(){ return 0; }
#endif
#include "PitchShifter.h"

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

static float buf[BLOCK];

static void fill(){
  for(int n = 0; n < BLOCK; ++n)
    buf[n] = (float)((n * 7) % 13) / 13.0f - 0.5f;
}

static void print(const char* name, Cost c){
  printf("%-44s %9.2f %9.1f\n", name, c.ns, c.cycles);
}

template<DelayInterpolation im>
static Cost row(const char* name, size_t heads, float shift, float crossfade,
                CrossfadeLaw law = XFADE_EQUAL_POWER, int32_t sync = 0){
  PitchShifter<im>* s = PitchShifter<im>::create(4800, BLOCK, heads, sync);
  s->setGrainSize(2400);
  s->setSyncRange(sync);
  s->setShift(shift);
  s->setCrossfade(crossfade);
  s->setFadeLaw(law);
  fill();
  Cost c = perSample([&]{
    s->process(buf, buf, BLOCK);
    sink = buf[0];
  });
  print(name, c);
  PitchShifter<im>::destroy(s);
  return c;
}

/** A synchronous layout (two heads, crossfade 1, or four) and its search's cost per jump */
static void syncRow(const char* name, size_t heads, float shift, int32_t sync){
  char plain[64];
  snprintf(plain, sizeof(plain), "  as plain");
  Cost p = row<DELAY_LINEAR>(plain, heads, shift, 1);
  Cost c = row<DELAY_LINEAR>(name, heads, shift, 1, XFADE_EQUAL_POWER, sync);
  // the heads jump grain/|1 - ratio| samples apart
  double between = 2400 / fabs(1 - pow(2, shift / 12));
  double perJump = (c.ns - p.ns) * between;
  printf("  search per jump: %.2f us, %.1f ns per sample of its block\n", perJump * 1e-3, perJump / BLOCK);
}

template<DelayInterpolation im>
static void ramp(const char* name){
  // one head sweeping at -1 sample per sample (an octave up), wrapping inside the line
  DelayLine<im>* line = DelayLine<im>::create(8192);
  float d = 4000;
  fill();
  print(name, perSample([&]{
    float e = d - BLOCK;
    if(e < 100)
      e = 4000;
    line->process(buf, buf, BLOCK, DelayTime(d), DelayTime(e));
    d = e;
    sink = buf[0];
  }));
  DelayLine<im>::destroy(line);
}

int main(){
  printf("%-44s %9s %9s\n", "pitch shifter (block 32, grain 2400)", "ns", "cycles");
  ramp<DELAY_LINEAR>("DelayLine ramped read, linear");
  ramp<DELAY_HERMITE>("DelayLine ramped read, Hermite");
  row<DELAY_LINEAR>("2 heads linear, +12, crossfade 1", 2, 12, 1);
  row<DELAY_LINEAR>("2 heads linear, -12, crossfade 1", 2, -12, 1);
  row<DELAY_LINEAR>("2 heads linear, +7, crossfade 1", 2, 7, 1);
  row<DELAY_LINEAR>("2 heads linear, +12, crossfade 1, linear law", 2, 12, 1, XFADE_LINEAR);
  row<DELAY_LINEAR>("2 heads linear, +12, crossfade 0.25", 2, 12, 0.25f);
  row<DELAY_HERMITE>("2 heads Hermite, +12, crossfade 1", 2, 12, 1);
  row<DELAY_LINEAR>("3 heads linear, +12", 3, 12, 1);
  row<DELAY_LINEAR>("4 heads linear, +12", 4, 12, 1);
  row<DELAY_HERMITE>("4 heads Hermite, +12", 4, 12, 1);
  syncRow("2 heads linear, +12, crossfade 1, sync 480", 2, 12, 480);
  syncRow("2 heads linear, -12, crossfade 1, sync 480", 2, -12, 480);
  syncRow("2 heads linear, +7, crossfade 1, sync 480", 2, 7, 480);
  syncRow("2 heads linear, +12, crossfade 1, sync 240", 2, 12, 240);
  syncRow("4 heads linear, +12, sync 480", 4, 12, 480);
  return 0;
}
