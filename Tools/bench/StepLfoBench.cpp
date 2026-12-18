/*
 * Host micro-benchmark: StepLfo as a stepper with glide and as a performer
 * (a curve per step), on the internal clock and following a 24 ppqn clock,
 * block-based at block size 32, against RandomLFO for scale. Prints
 * ns/sample and, from the clock given as the first argument in GHz
 * (default 3), host cycles/sample, for relative comparison on one machine
 * only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/StepLfoBench.cpp \
 *     -o /tmp/StepLfoBench && /tmp/StepLfoBench 3.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include "StepLfo.h"
#include "RandomLFO.h"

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
  float buf[BLOCK];
  FloatArray out(buf, BLOCK);

  StepLfo stepper(SR), performer(SR), clocked(SR);
  StepLfo* all[] = {&stepper, &performer, &clocked};
  for(StepLfo* l : all){
    l->setSteps(16);
    l->setSync(1, 16);
    l->setTempo(140);
    l->setGlide(0.3f);
    for(int i = 0; i < 16; ++i)
      l->setStepLevel(i, (i % 5) * 0.4f - 0.8f);
  }
  for(int i = 0; i < 16; ++i)
    performer.setStepCurve(i, (StepLfo::Curve)(i % StepLfo::CURVE_COUNT));
  RandomLFO random(SR, 1);
  random.setFrequency(4);
  long n = 0;

  struct { const char* name; double ns; } rows[] = {
    {"StepLfo stepper + glide", nsPerSample([&]{ stepper.generate(out); sink = buf[0]; })},
    {"StepLfo performer + glide", nsPerSample([&]{ performer.generate(out); sink = buf[0]; })},
    {"StepLfo on 24 ppqn clock", nsPerSample([&]{
      // a clock every 1000 samples (120 bpm), at block starts
      if(n % 1000 < BLOCK)
        clocked.midi(0xf8);
      n += BLOCK;
      clocked.generate(out);
      sink = buf[0];
    })},
    {"RandomLFO", nsPerSample([&]{ random.generate(out); sink = buf[0]; })},
  };
  printf("%-28s %10s %14s\n", "block", "ns/sample", "cycles/sample");
  for(auto& r : rows)
    printf("%-28s %10.3f %14.2f\n", r.name, r.ns, r.ns * ghz);
  return 0;
}
