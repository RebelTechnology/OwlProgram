/*
 * Host micro-benchmark: EksString (EksString.h) at block size 32 and 128,
 * ringing at 55, 440 and 3520 Hz with the pick comb off and on, a pluck
 * (the noise burst) every block, and an EksStringBank of 6 and 12
 * sympathetic strings with an input; also the cost of setFrequency() (the
 * loop's design). Prints ns and timestamp counter cycles (x86 only; the TSC
 * runs at the nominal clock, not the boosted one) per string per sample.
 * Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/EksStringBench.cpp -o /tmp/EksStringBench && /tmp/EksStringBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "EksString.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(long count, F f){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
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

static void print(const char* what, float f, size_t block, Cost c){
  printf("%-22s %8.0f %6zu %14.2f %16.1f\n", what, f, block, c.ns, c.cycles);
}

int main(){
  const float freqs[] = {55, 440, 3520};
  const size_t blocks[] = {32, 128};
  const long samples = 4000000;
  printf("%-22s %8s %6s %14s %16s\n", "case", "Hz", "block", "ns/str/smp", "cycles/str/smp");
  for(size_t block : blocks){
    float in[128], out[128];
    for(size_t i = 0; i < block; ++i)
      in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
    for(float f : freqs){
      EksString* s = EksString::create(SR, 20);
      s->setFrequency(f);
      s->setDecay(4);
      s->setDecayStretch(0.3f);
      s->setBrightness(0.6f);
      s->setPickDirection(0.3f);
      s->pluck();
      long n = samples / block * block;
      print("ring", f, block, best(n, [&]{
        for(long i = 0; i < n; i += block){
          s->generate(out, block);
          sink = out[0];
        }
      }));
      s->setPickPosition(0.13f);
      print("ring, pick comb", f, block, best(n, [&]{
        for(long i = 0; i < n; i += block){
          s->process(in, out, block);
          sink = out[0];
        }
      }));
      print("pluck every block", f, block, best(n, [&]{
        for(long i = 0; i < n; i += block){
          s->pluck(0.9f);
          s->process(in, out, block);
          sink = out[0];
        }
      }));
      EksString::destroy(s);
    }
    for(size_t count : {6, 12}){
      EksStringBank* bank = EksStringBank::create(SR, count, 20, 128);
      for(size_t k = 0; k < count; ++k){
        bank->getString(k)->setFrequency(82.4f * (1 + 0.25f * k));
        bank->getString(k)->setDecay(3);
      }
      bank->setCoupling(0.05f);
      long n = samples / count / block * block;
      char what[32];
      snprintf(what, sizeof(what), "bank of %zu", count);
      print(what, 0, block, best(n * count, [&]{
        for(long i = 0; i < n; i += block){
          bank->process(in, out, block);
          sink = out[0];
        }
      }));
      EksStringBank::destroy(bank);
    }
  }
  EksString* s = EksString::create(SR, 20);
  const long designs = 200000;
  Cost c = best(designs, [&, k = 0L]() mutable {
    for(long i = 0; i < designs; ++i)
      s->setFrequency(100 + (k++ & 1023));
    sink = s->getRho();
  });
  printf("setFrequency(): %.1f ns, %.0f cycles\n", c.ns, c.cycles);
  EksString::destroy(s);
  return 0;
}
