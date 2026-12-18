/*
 * Host micro-benchmark: PitchShifter layouts (2 heads with full and short
 * crossfades, 3 and 4 heads), interpolations and shifts, plain and with
 * pitch-synchronous jumps, against one ramped DelayLine read (a single
 * moving head with no gains). Prints ns and cycles per sample at block 32
 * with a grain of 2400 (50 ms). The synchronous rows time each block (the
 * least of several runs) and give the plain and synchronous layouts' mean
 * block and worst block, and the synchronous worst over the plain mean: how
 * far above the steady figure the jump searches, spread over the blocks
 * before each jump, take a block, also with a 5 Hz vibrato on the shift
 * (a new rate every block, moving every jump). Cycles are the x86
 * time-stamp counter's (nominal clock, not the core's boosted one);
 * elsewhere the column is 0. Relative figures for one machine only: device
 * CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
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

template<InterpolationMethod im>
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

struct Blocks {
  double mean, worst;
};

/**
 * Each block's time over 0.4 s (several jumps of every head) after 0.5 s
 * of warm-up, the least of 25 runs from a new shifter (so a block's figure
 * is its own cost, not the host's noise): their mean and the worst
 */
static Blocks perBlock(size_t heads, float shift, int32_t sync, int32_t grain, int block, float vibrato){
  static const int WARM = 24000, TIMED = 19200, REPS = 25;
  static float in[WARM + TIMED], out[64];
  for(int n = 0; n < WARM + TIMED; ++n)
    in[n] = 0.5f*sinf(0.0631f*n) + 0.3f*sinf(0.211f*n);
  const int blocks = TIMED / block;
  double* best = new double[blocks];
  for(int b = 0; b < blocks; ++b)
    best[b] = 1e30;
  for(int rep = 0; rep < REPS; ++rep){
    PitchShifter<LINEAR_INTERPOLATION>* s = PitchShifter<LINEAR_INTERPOLATION>::create(4800, block, heads, sync);
    s->setGrainSize(grain);
    s->setSyncRange(sync);
    s->setShift(shift);
    for(int n = 0; n < WARM; n += block){
      if(vibrato != 0)
        s->setShift(shift + vibrato*sinf(2*M_PI*5*n/48000));
      s->process(in + n, out, block);
    }
    for(int b = 0; b < blocks; ++b){
      if(vibrato != 0)
        s->setShift(shift + vibrato*sinf(2*M_PI*5*(WARM + b*block)/48000));
      auto start = std::chrono::steady_clock::now();
      s->process(in + WARM + b*block, out, block);
      std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
      sink = out[0];
      if(dt.count() < best[b])
        best[b] = dt.count();
    }
    PitchShifter<LINEAR_INTERPOLATION>::destroy(s);
  }
  Blocks r = {0, 0};
  for(int b = 0; b < blocks; ++b){
    r.mean += best[b] / blocks;
    r.worst = best[b] > r.worst ? best[b] : r.worst;
  }
  delete[] best;
  return r;
}

/**
 * A synchronous layout (two heads, crossfade 1, or four) against the plain
 * one: per sample, then per block, the worst block over the plain layout's
 * mean (the steady figure)
 */
static void syncRow(const char* name, size_t heads, float shift, int32_t sync, int32_t grain = 2400,
                    int block = BLOCK, float vibrato = 0){
  printf("%s\n", name);
  Blocks p = perBlock(heads, shift, 0, grain, block, vibrato);
  Blocks c = perBlock(heads, shift, sync, grain, block, vibrato);
  printf("  per block of %d, ns: plain mean %.0f, worst %.0f; synchronous mean %.0f, worst %.0f"
         " (%.2f x the plain mean)\n", block, p.mean, p.worst, c.mean, c.worst, c.worst / p.mean);
}

template<InterpolationMethod im>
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
  ramp<LINEAR_INTERPOLATION>("DelayLine ramped read, linear");
  ramp<HERMITE_INTERPOLATION>("DelayLine ramped read, Hermite");
  row<LINEAR_INTERPOLATION>("2 heads linear, +12, crossfade 1", 2, 12, 1);
  row<LINEAR_INTERPOLATION>("2 heads linear, -12, crossfade 1", 2, -12, 1);
  row<LINEAR_INTERPOLATION>("2 heads linear, +7, crossfade 1", 2, 7, 1);
  row<LINEAR_INTERPOLATION>("2 heads linear, +12, crossfade 1, linear law", 2, 12, 1, XFADE_LINEAR);
  row<LINEAR_INTERPOLATION>("2 heads linear, +12, crossfade 0.25", 2, 12, 0.25f);
  row<HERMITE_INTERPOLATION>("2 heads Hermite, +12, crossfade 1", 2, 12, 1);
  row<LINEAR_INTERPOLATION>("3 heads linear, +12", 3, 12, 1);
  row<LINEAR_INTERPOLATION>("4 heads linear, +12", 4, 12, 1);
  row<HERMITE_INTERPOLATION>("4 heads Hermite, +12", 4, 12, 1);
  syncRow("2 heads linear, +12, crossfade 1, sync 480", 2, 12, 480);
  syncRow("2 heads linear, -12, crossfade 1, sync 480", 2, -12, 480);
  syncRow("2 heads linear, +7, crossfade 1, sync 480", 2, 7, 480);
  syncRow("2 heads linear, +12, crossfade 1, sync 240", 2, 12, 240);
  syncRow("4 heads linear, +12, sync 480", 4, 12, 480);
  syncRow("2 heads linear, -12, sync 480, grain 2048, block 16", 2, -12, 480, 2048, 16);
  syncRow("2 heads linear, +12, sync 480, grain 480", 2, 12, 480, 480);
  syncRow("2 heads linear, +19, sync 480, grain 480", 2, 19, 480, 480);
  syncRow("2 heads linear, +12 +-0.5 at 5 Hz, sync 480", 2, 12, 480, 2400, BLOCK, 0.5f);
  syncRow("2 heads linear, -12 +-0.5 at 5 Hz, sync 480", 2, -12, 480, 2400, BLOCK, 0.5f);
  syncRow("2 heads linear, +7 +-0.1 at 5 Hz, sync 480", 2, 7, 480, 2400, BLOCK, 0.1f);
  syncRow("4 heads linear, +12 +-0.5 at 5 Hz, sync 480", 4, 12, 480, 2400, BLOCK, 0.5f);
  syncRow("2 heads linear, +12 +-0.5 at 5 Hz, sync 480, grain 480", 2, 12, 480, 480, BLOCK, 0.5f);
  return 0;
}
