/*
 * Host micro-benchmark: SpringTank (SpringTank.h) at block size 32, mono,
 * for the full model (100 low-chirp and 200 wide-band sections), the
 * low-chirp branch alone (an OWL2 candidate) and a 50-section lite tank, at
 * a fractional stretch (fc 4300 Hz, Thiran) and an integer one (fc 4000 Hz,
 * k = 6), and the same with the downsampled low branch (createDownsampled():
 * k = 2 at fi = 4 fc; the k column is fi / fs), the wide-band branch in its
 * crossover form (create()'s crossover argument: 100 sections of stretch 2)
 * and the downsampled loop's read loss (setReadLoss()); and D1L SpaceTape
 * Lite's tank (30 and 10 sections, fc 4000 Hz, an integer ratio, with the
 * loss), with its lowpass at fi (setInternalLowpass()), and one low-chirp
 * section alone: the downsampled tank's fixed work. Prints ns and timestamp counter cycles (x86 only; the TSC runs at
 * the nominal clock, not the boosted one) per sample and per section.
 * Each figure is the best of 100 runs of 0.1 s, so that a loaded host's
 * preemptions drop out. Relative figures for one machine only: device CPU
 * comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/SpringTankBench.cpp -o /tmp/SpringTankBench && /tmp/SpringTankBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "SpringTank.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 4800L;
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(long count, F f){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < 100; ++rep){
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

static void run(const char* name, size_t low, size_t high, float fc, bool downsampled = false,
                bool crossover = false, bool loss = false, bool internal = false){
  SpringTank* t = downsampled ? SpringTank::createDownsampled(SR, low, high, 2000, 0.1f, crossover)
    : SpringTank::create(SR, low, high, 2000, 0.1f, crossover);
  t->setFc(fc);
  t->setReadLoss(loss);
  t->setInternalLowpass(internal);
  t->setDecay(3);
  t->setDrip(0.5f);
  static float buf[BLOCK];
  Cost c = best(SAMPLES, [&]{
    for(long i = 0; i < SAMPLES; i += BLOCK){
      for(size_t j = 0; j < BLOCK; ++j)
        buf[j] = (float)(((i + j) * 7919) % 113) / 113.0f - 0.5f;
      t->process(buf, buf, BLOCK);
      sink = buf[0];
    }
  });
  printf("%-34s %4zu %4zu %7.4g %10.2f %10.1f %9.2f\n", name, low, high,
         downsampled ? t->getRatio() : t->getCascade()->getStretch(), c.ns, c.cycles, c.cycles / (low + high));
  SpringTank::destroy(t);
}

int main(){
  printf("block %zu\n%-34s %4s %4s %7s %10s %10s %9s\n", BLOCK, "tank", "M_lf", "M_hf",
         "k", "ns/sample", "cyc/sample", "cyc/sect");
  run("full, fc 4300 (fractional k)", 100, 200, 4300);
  run("full, fc 4000 (integer k)", 100, 200, 4000);
  run("low chirps only, fc 4300", 100, 0, 4300);
  run("low chirps only, fc 4000", 100, 0, 4000);
  run("lite, fc 4300", 50, 0, 4300);
  run("downsampled full, fc 4300", 100, 200, 4300, true);
  run("downsampled full, fc 3000", 100, 200, 3000, true);
  run("downsampled low chirps only, fc 4300", 100, 0, 4300, true);
  run("downsampled low chirps only, fc 3000", 100, 0, 3000, true);
  run("downsampled lite, fc 4300", 50, 0, 4300, true);
  run("crossover full, fc 4300", 100, 200, 4300, false, true);
  run("downsampled crossover full, fc 4300", 100, 200, 4300, true, true);
  run("downsampled crossover + loss, fc 4300", 100, 200, 4300, true, true, true);
  run("downsampled low only + loss, fc 4300", 100, 0, 4300, true, false, true);
  run("lite tank (D1L), fc 4000", 30, 10, 4000, true, false, true);
  run("lite tank, internal lowpass", 30, 10, 4000, true, false, true, true);
  run("fixed work (1 section), fc 4000", 1, 0, 4000, true, false, true);
  run("fixed work, internal lowpass", 1, 0, 4000, true, false, true, true);
  return 0;
}
