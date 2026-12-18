/*
 * Host micro-benchmark: Drift (pitch ratios, pitch and cutoff ratios, and
 * once per block) and RcEnvelope against AdsrEnvelope, block-based at block
 * size 32. Prints ns/sample and, from the clock given as the first argument
 * in GHz (default 3), host cycles/sample, for relative comparison on one
 * machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/DriftBench.cpp \
 *     -o /tmp/DriftBench && /tmp/DriftBench 3.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include "Drift.h"
#include "AdsrEnvelope.h"

static const float SR = 48000;
static const int BLOCK = 32;
static const long SAMPLES = 48000L * 200;

static volatile float sink;

template<class F>
static double nsPerSample(F f){
  double best = 1e30;
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    for(long i = 0; i < SAMPLES; i += BLOCK)
      f();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    best = dt.count() / SAMPLES < best ? dt.count() / SAMPLES : best;
  }
  return best;
}

int main(int argc, char** argv){
  const double ghz = argc > 1 ? atof(argv[1]) : 3.0;
  float buf[BLOCK], buf2[BLOCK], in[BLOCK];
  FloatArray out(buf, BLOCK), out2(buf2, BLOCK), input(in, BLOCK);
  for(int i = 0; i < BLOCK; ++i)
    in[i] = 0.5f;

  Drift pitch(SR, 1), both(SR, 2), block(SR, 3);
  Drift* all[] = {&pitch, &both, &block};
  for(Drift* d : all){
    d->setRate(1);
    d->setDetune(10);
    d->setCutoffSlop(100);
  }
  RcEnvelope rc(SR);
  rc.setSustain(0.5f);
  rc.setRelease(0.2f);
  AdsrEnvelope<false> adsr(SR);
  adsr.setSustain(0.5f);
  adsr.setRelease(0.2f);
  long n = 0;
  // a note every 0.5 s, gate off half way, so every stage is timed
  auto gates = [&](Envelope& e){
    if(n % 24000 == 0)
      e.gate(true);
    else if(n % 24000 == 12000)
      e.gate(false);
  };

  struct { const char* name; double ns; } rows[] = {
    {"Drift pitch", nsPerSample([&]{ pitch.generate(out); sink = buf[0]; })},
    {"Drift pitch + cutoff", nsPerSample([&]{ both.generate(out, out2); sink = buf[0] + buf2[0]; })},
    {"Drift per block", nsPerSample([&]{ sink = block.getPitchRatio() + block.getCutoffRatio(); block.advance(BLOCK); })},
    {"RcEnvelope process", nsPerSample([&]{ gates(rc); n += BLOCK; rc.process(input, out); sink = buf[0]; })},
    {"AdsrEnvelope<false> process", nsPerSample([&]{ gates(adsr); n += BLOCK; adsr.process(input, out); sink = buf[0]; })},
  };
  printf("%-28s %10s %14s\n", "block", "ns/sample", "cycles/sample");
  for(auto& r : rows)
    printf("%-28s %10.3f %14.2f\n", r.name, r.ns, r.ns * ghz);
  return 0;
}
