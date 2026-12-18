/*
 * Host micro-benchmark: ParamResponse and ParamMorph (ParamResponse.h), one
 * parameter's per-block work at block size 32: a knob reading (setControl)
 * and the mode's advancing call. Prints ns and TSC cycles per sample, for
 * relative comparison on one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/ParamResponseBench.cpp \
 *     LibSource/SimpleValue.cpp -o /tmp/ParamResponseBench && /tmp/ParamResponseBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include "ParamResponse.h"

void assert_failed(const char* msg, const char* location, int line){
  fprintf(stderr, "%s: %s line %d\n", msg, location, line);
  abort();
}
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
static unsigned long long ticks(){ return __rdtsc(); }
#else
static unsigned long long ticks(){ return 0; }
#endif

static const float SR = 48000;
static const int BLOCK = 32;
static const long SAMPLES = 48000L * 200;

static volatile float sink;

struct Cost { double ns, cycles; };

template<class F>
static Cost perSample(F f){
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    unsigned long long t0 = ticks();
    for(long i = 0; i < SAMPLES; i += BLOCK)
      f(i);
    unsigned long long t1 = ticks();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    if(dt.count() / SAMPLES < best.ns)
      best = {dt.count() / SAMPLES, (double)(t1 - t0) / SAMPLES};
  }
  return best;
}

// A knob that keeps moving: a triangle of 1 Hz, read once per block
static float knob(long i){
  long p = i % 48000;
  return p < 24000 ? p / 24000.0f : (48000 - p) / 24000.0f;
}

int main(){
  float out[BLOCK], gFrom[BLOCK], gTo[BLOCK];
  ParamResponse* glide = ParamResponse::create(PARAM_GLIDE, 0, 1, 0, SR);
  ParamResponse* glideExp = ParamResponse::create(PARAM_GLIDE, 20, 20000, 0, SR, 0.5f);
  ParamResponse* settled = ParamResponse::create(PARAM_GLIDE, 0, 1, 0.5f, SR);
  ParamResponse* fade = ParamResponse::create(PARAM_CROSSFADE, 0, 1, 0, SR);
  ParamResponse* snap = ParamResponse::create(PARAM_SNAP, 0, 1, 0, SR);
  const size_t M = 8;
  ParamResponse* morphed[M];
  ParamMorph<M>* morph = ParamMorph<M>::create();
  for(size_t i = 0; i < M; ++i){
    morphed[i] = ParamResponse::create(PARAM_GLIDE, 0, 1, 0, SR);
    morph->add(morphed[i], i / 8.0f, 1 - i / 8.0f);
  }
  fade->setFadeTime(0.01f);

  struct { const char* name; Cost c; } rows[] = {
    {"glide, process(), knob moving", perSample([&](long i){
      glide->setControl(knob(i)); glide->process(out, BLOCK); sink = out[0]; })},
    {"glide, next(), knob moving", perSample([&](long i){
      glide->setControl(knob(i)); sink = glide->next(BLOCK); })},
    {"glide EXP skew, process(), knob moving", perSample([&](long i){
      glideExp->setControl(knob(i)); glideExp->process(out, BLOCK); sink = out[0]; })},
    {"glide, process(), settled", perSample([&](long){
      settled->setControl(0.5f); settled->process(out, BLOCK); sink = out[0]; })},
    {"crossfade, crossfade(), knob moving", perSample([&](long i){
      fade->setControl(knob(i)); fade->crossfade(gFrom, gTo, BLOCK); sink = gFrom[0] + gTo[0]; })},
    {"snap, next(), knob moving", perSample([&](long i){
      snap->setControl(knob(i)); sink = snap->next(BLOCK); })},
    {"morph of 8 glides, set() + 8 next()", perSample([&](long i){
      morph->set(knob(i));
      float s = 0;
      for(size_t k = 0; k < M; ++k) s += morphed[k]->next(BLOCK);
      sink = s; })},
  };
  printf("block %d\n%-42s %10s %14s\n", BLOCK, "per block of one parameter", "ns/sample", "cycles/sample");
  for(auto& r : rows)
    printf("%-42s %10.3f %14.2f\n", r.name, r.c.ns, r.c.cycles);

  ParamResponse::destroy(glide);
  ParamResponse::destroy(glideExp);
  ParamResponse::destroy(settled);
  ParamResponse::destroy(fade);
  ParamResponse::destroy(snap);
  for(size_t i = 0; i < M; ++i)
    ParamResponse::destroy(morphed[i]);
  ParamMorph<M>::destroy(morph);
  return 0;
}
