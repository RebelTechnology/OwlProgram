/*
 * Host micro-benchmark: RandomLFO, BandLimitedNoise and QuadratureLFO
 * against SineOscillator and QuadratureSineOscillator, block-based generate()
 * at block size 32. Prints ns/sample, for relative comparison on one machine
 * only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/RandomLFOBench.cpp \
 *     -o /tmp/RandomLFOBench && /tmp/RandomLFOBench
 */
#include <stdio.h>
#include <chrono>
#include "SineOscillator.h"
#include "QuadratureSineOscillator.h"
#include "RandomLFO.h"
#include "QuadratureLFO.h"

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

int main(){
  float buf[BLOCK], buf2[BLOCK];
  ComplexFloat cbuf[BLOCK];
  FloatArray out(buf, BLOCK), out2(buf2, BLOCK);
  ComplexFloatArray cout(cbuf, BLOCK);

  SineOscillator sine(SR);
  sine.setFrequency(0.7f);
  QuadratureSineOscillator qsine;
  qsine.setSampleRate(SR);
  qsine.setFrequency(0.7f);
  QuadratureLFO qlfo(SR);
  qlfo.setFrequency(0.7f);
  RandomLFO wander(SR, 1);
  wander.setFrequency(0.7f);
  BandLimitedNoise wow(SR, 2, BandLimitedNoise::WOW_LOW, BandLimitedNoise::WOW_HIGH);
  BandLimitedNoise flutter(SR, 3, BandLimitedNoise::FLUTTER_LOW, BandLimitedNoise::FLUTTER_HIGH);

  struct { const char* name; double ns; } rows[] = {
    {"SineOscillator", nsPerSample([&]{ sine.generate(out); sink = buf[0]; })},
    {"QuadratureSineOscillator", nsPerSample([&]{ qsine.generate(cout); sink = cbuf[0].re; })},
    {"QuadratureLFO", nsPerSample([&]{ qlfo.generate(cout); sink = cbuf[0].re; })},
    {"QuadratureLFO (cos, sin)", nsPerSample([&]{ qlfo.generate(out, out2); sink = buf[0] + buf2[0]; })},
    {"RandomLFO", nsPerSample([&]{ wander.generate(out); sink = buf[0]; })},
    {"BandLimitedNoise wow", nsPerSample([&]{ wow.generate(out); sink = buf[0]; })},
    {"BandLimitedNoise flutter", nsPerSample([&]{ flutter.generate(out); sink = buf[0]; })},
  };
  const double ref = rows[0].ns;
  printf("%-28s %10s %10s\n", "generator", "ns/sample", "vs sine");
  for(auto& r : rows)
    printf("%-28s %10.3f %10.2f\n", r.name, r.ns, r.ns / ref);
  return 0;
}
