/*
 * Host micro-benchmark: TapeStage.h at block size 32, against an inline
 * tanhf, for a 1 kHz sine at full scale: TapeSaturator in each mode,
 * TapeEQ, TapeTransport with three heads, and the whole TapeStage with
 * wow and flutter. Prints ns per sample and, on x86-64, TSC cycles per
 * sample (the TSC counts at its nominal rate, not the core clock, so treat
 * the cycles as a scaled ns figure). Relative figures for one machine only:
 * device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/TapeStageBench.cpp -o /tmp/TapeStageBench && /tmp/TapeStageBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "TapeStage.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 100;
static volatile float sink;

static uint64_t ticks(){
#if defined(__x86_64__)
  return __rdtsc();
#else
  return 0;
#endif
}

struct Cost {
  double ns, cycles;
};

// the best of five runs of SAMPLES samples of block(in, out), per sample
template<class F>
static Cost perSample(F block){
  // 1 kHz is 48 samples a period: the input repeats every 3 blocks
  static float in[3][BLOCK], out[BLOCK];
  for(size_t b = 0; b < 3; ++b)
    for(size_t i = 0; i < BLOCK; ++i)
      in[b][i] = sinf(2 * M_PI * (b * BLOCK + i) / 48.0f);
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    uint64_t t0 = ticks();
    for(long i = 0, b = 0; i < SAMPLES; i += BLOCK, b = b == 2 ? 0 : b + 1){
      block(in[b], out);
      sink = out[0];
    }
    uint64_t t1 = ticks();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    best.ns = dt.count() / SAMPLES < best.ns ? dt.count() / SAMPLES : best.ns;
    best.cycles = (double)(t1 - t0) / SAMPLES < best.cycles ? (double)(t1 - t0) / SAMPLES : best.cycles;
  }
  return best;
}

int main(){
  TapeSaturator* sat[3];
  for(int m = 0; m < 3; ++m){
    sat[m] = TapeSaturator::create(SR, 2.0f, m == 2 ? 0.0f : 0.2f);
    sat[m]->setMode((TapeSaturator::Mode)m);
  }
  TapeEQ* eq = TapeEQ::create(SR);
  TapeTransport* transport = TapeTransport::create(SR, 480, 48000);
  transport->setWow(0.002f);
  transport->setFlutter(0.001f);
  transport->setDelay(12000);
  TapeStage* stage = TapeStage::create(SR);
  stage->getTransport()->setWow(0.002f);
  stage->getTransport()->setFlutter(0.001f);
  stage->getSaturator()->setDrive(2.0f);

  auto tanh = [](float* in, float* out){
    for(size_t i = 0; i < BLOCK; ++i)
      out[i] = tanhf(2.0f * in[i]);
  };
  auto saturator = [](TapeSaturator* s){
    return [s](float* in, float* out){ s->process(in, out, BLOCK); };
  };
  auto heads = [transport](float* in, float* out){
    for(size_t i = 0; i < BLOCK; ++i){
      transport->advance();
      out[i] = transport->getHeadDelay(0) + transport->getHeadDelay(1) + transport->getHeadDelay(2);
    }
  };

  struct { const char* name; Cost c; } rows[] = {
    {"tanhf, inline", perSample(tanh)},
    {"TapeSaturator TANH", perSample(saturator(sat[0]))},
    {"TapeSaturator TANH_ADAA", perSample(saturator(sat[1]))},
    {"TapeSaturator HYSTERESIS", perSample(saturator(sat[2]))},
    {"TapeEQ", perSample([eq](float* in, float* out){ eq->process(in, out, BLOCK); })},
    {"TapeTransport, 3 head delays", perSample(heads)},
    {"TapeStage (ADAA, wow+flutter)", perSample([stage](float* in, float* out){ stage->process(in, out, BLOCK); })},
  };
  printf("%-32s %10s %12s\n", "block 32, 1 kHz full scale", "ns/sample", "TSC/sample");
  for(auto& r : rows)
    printf("%-32s %10.3f %12.2f\n", r.name, r.c.ns, r.c.cycles);

  for(int m = 0; m < 3; ++m)
    TapeSaturator::destroy(sat[m]);
  TapeEQ::destroy(eq);
  TapeTransport::destroy(transport);
  TapeStage::destroy(stage);
  return 0;
}
