/*
 * Host micro-benchmark: a six-operator FmVoice (FmOp.h) at block size 32,
 * every operator sounding (held at output level 99, ratios 1 to 6 at
 * A3), in algorithm 1 (two stacks), 5 (three pairs), 16 (one carrier, five
 * modulators), 32 (six carriers) and 4 (the operator 4 to 6 feedback loop,
 * computed a sample at a time), with feedback 6 (oversampled, the
 * default) and the index limit on; then algorithm 1 with the limit off
 * and with feedback 0; algorithms 1 and 32 in the DX7 and spectrum-limit
 * feedback modes; algorithm 1 with the LFO's pitch and amplitude
 * modulation; against one FmOp, modulated, rendering a block. Prints ns and timestamp counter
 * cycles (x86 only; the TSC runs at the nominal clock, not the boosted
 * one) per sample, and the voice's cost in operators (voice over one
 * operator).
 *
 * Device estimate: owl-fx-kb 14 puts a sine-table operator with linear
 * interpolation at 10 to 15 Cortex-M7 cycles a sample, so a voice costs
 * its operator count times that, against the Genius's 10,000 cycles a
 * sample at 48 kHz; the Alchemist (Cortex-M4, no cache, a single-issue
 * pipeline) is taken at 1.5 times the M7 cycles, against 3,500. Printed
 * as % of each, per voice. Estimates only: device CPU comes from HIL. The
 * best of 25 short runs, to ride out a loaded host.
 *
 * Build and run from the OwlProgram directory, at the device build's -O3
 * (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/FmOpBench.cpp -o /tmp/FmOpBench && /tmp/FmOpBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "FmOp.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const double M7_OP_LO = 10, M7_OP_HI = 15;
static const double M4_FACTOR = 1.5;
static const double GENIUS_CYCLES = 10000, ALCHEMIST_CYCLES = 3500;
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
  const long samples = 96000 / BLOCK * BLOCK;
  float out[BLOCK];
  FmSineTable* table = FmSineTable::create();

  float mod[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    mod[i] = 0.5f * sinf(0.3f * i);
  FmOp op;
  op.setFrequency(440, SR);
  Cost one = best(samples, [&]{
    for(long i = 0; i < samples; i += BLOCK){
      op.render(table, out, mod, 2, 2, 1, 1, BLOCK);
      sink = out[0];
    }
  });
  printf("%-22s %10s %12s %8s %18s %18s\n", "case", "ns/smp", "cycles/smp", "ops",
         "Genius %/voice", "Alchemist %/voice");
  printf("%-22s %10.3f %12.2f %8s\n", "FmOp, modulated", one.ns, one.cycles, "1");

  const int OS = FmVoice::FEEDBACK_OVERSAMPLED, DX7 = FmVoice::FEEDBACK_DX7,
    SPEC = FmVoice::FEEDBACK_SPECTRUM_LIMIT;
  struct Case {
    const char* name;
    int alg;
    int feedback;
    bool limit;
    int mode;
    bool lfo;
  };
  const Case cases[] = {
    {"alg 1, fb 6", 1, 6, true, OS, false},
    {"alg 5, fb 6", 5, 6, true, OS, false},
    {"alg 16, fb 6", 16, 6, true, OS, false},
    {"alg 32, fb 6", 32, 6, true, OS, false},
    {"alg 4 (loop), fb 6", 4, 6, true, OS, false},
    {"alg 1, fb 6, no limit", 1, 6, false, OS, false},
    {"alg 1, fb 0", 1, 0, true, OS, false},
    {"alg 1, fb 6, DX7 fb", 1, 6, true, DX7, false},
    {"alg 1, fb 6, spectrum", 1, 6, true, SPEC, false},
    {"alg 32, fb 6, DX7 fb", 32, 6, true, DX7, false},
    {"alg 32, fb 6, spectrum", 32, 6, true, SPEC, false},
    {"alg 1, fb 6, LFO", 1, 6, true, OS, true},
  };
  for(const Case& c : cases){
    FmPatch p;
    p.init();
    p.algorithm = c.alg - 1;
    p.feedback = c.feedback;
    for(int k = 0; k < 6; ++k){
      p.op[k].outputLevel = 99;
      p.op[k].coarse = k + 1;
      p.op[k].ampModSens = c.lfo ? 2 : 0;
    }
    if(c.lfo){
      p.lfoWave = FmLfo::SINE;
      p.lfoPitchDepth = 20;
      p.pitchModSens = 3;
      p.lfoAmpDepth = 50;
    }
    FmVoice* v = FmVoice::create(SR, BLOCK, table);
    v->setPatch(p);
    v->setFeedbackMode(c.mode);
    v->setIndexLimit(c.limit ? SR / 2 : 0);
    v->noteOn(57, 100);
    Cost cost = best(samples, [&]{
      for(long i = 0; i < samples; i += BLOCK){
        v->generate(FloatArray(out, BLOCK));
        sink = out[0];
      }
    });
    double ops = cost.ns / one.ns;
    printf("%-22s %10.3f %12.2f %8.2f %8.1f to %5.1f %8.1f to %5.1f\n", c.name, cost.ns, cost.cycles, ops,
           100 * ops * M7_OP_LO / GENIUS_CYCLES, 100 * ops * M7_OP_HI / GENIUS_CYCLES,
           100 * ops * M7_OP_LO * M4_FACTOR / ALCHEMIST_CYCLES,
           100 * ops * M7_OP_HI * M4_FACTOR / ALCHEMIST_CYCLES);
    FmVoice::destroy(v);
  }
  FmSineTable::destroy(table);
  return 0;
}
