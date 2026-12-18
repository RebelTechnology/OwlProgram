/*
 * Host micro-benchmark: EarlyReflections (EarlyReflections.h) at block size
 * 32, mono and stereo: scattered tables of 16 to 256 taps over 80 ms, a
 * shoebox room to order 3 (62 images per output, fewer taps where two share a sample), and the same room during
 * a size crossfade (both tables rendered); then the same tables with their
 * taps in filtered groups (scatter: tap m in group m % 4; room: one group
 * per reflection order, three groups), to show the groups' cost; and the
 * scattered tables with the blocked render (setBlockedRender()), settled and
 * fading. Prints taps per output, ns and
 * timestamp counter cycles (x86 only; the TSC runs at the nominal clock, not
 * the boosted one) per sample, cycles per tap, and the cost of one setter
 * (scatter() or setRoom()). Relative figures for one machine only: device
 * CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/EarlyReflectionsBench.cpp -o /tmp/EarlyReflectionsBench && /tmp/EarlyReflectionsBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "EarlyReflections.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 10;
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

enum Kind { SCATTER, ROOM, FADING, SCATTER_FADING };

// filtered groups: 0 for none

static void run(const char* name, Kind kind, size_t taps, size_t outputs, size_t groups = 0, bool blocked = false){
  EarlyReflections* er = EarlyReflections::create(SR, 0.15f, 256, outputs);
  er->setBlockedRender(blocked);
  EarlyReflections::Room room;
  room.groups = groups ? (int)groups : 1;
  for(size_t j = 0; j < groups; ++j)
    er->setGroupFilter(j, 0.9f - 0.1f * j, 0.5f - 0.1f * j, 2000.0f + 1000.0f * j);
  auto setup = [&](int r){
    if(kind == SCATTER || kind == SCATTER_FADING){
      er->scatter(taps, 0.08f, EarlyReflections::DECAY, 0.3f, r);
      if(groups){
        // the scattered pattern again, tap m in group m % groups
        float t[256], g[256];
        uint8_t q[256];
        for(size_t c = 0; c < outputs; ++c){
          size_t n = er->getPatternCount(c);
          for(size_t m = 0; m < n; ++m){
            t[m] = er->getPatternTime(c, m);
            g[m] = er->getPatternGain(c, m);
            q[m] = (uint8_t)(m % groups);
          }
          er->setTaps(c, t, g, n, q);
        }
      }
    }else{
      er->setRoom(room);
    }
  };
  setup(0);
  static float in[BLOCK], left[BLOCK], right[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
  er->process(in, left, BLOCK);
  // FADING: a fade longer than the run, so every block renders two tables
  const bool fading = kind == FADING || kind == SCATTER_FADING;
  er->setFadeLength(fading ? 1u << 30 : 0);
  if(fading)
    er->setSize(1.1f);
  Cost c = best(SAMPLES, [&]{
    for(long i = 0; i < SAMPLES; i += BLOCK){
      if(outputs > 1)
        er->process(in, left, right, BLOCK);
      else
        er->process(in, left, BLOCK);
      sink = left[0];
    }
  });
  const int reps = 50;
  er->setFadeLength(0);
  Cost set = best(reps, [&]{
    for(int r = 0; r < reps; ++r)
      setup(r);
  });
  size_t n = er->getTapCount(0);
  printf("%-30s %4zu %5zu %10.2f %10.1f %8.2f %10.0f\n", name, outputs, n,
         c.ns, c.cycles, c.cycles / (n * outputs), set.cycles);
  EarlyReflections::destroy(er);
}

int main(){
  printf("block %zu\n%-30s %4s %5s %10s %10s %8s %10s\n", BLOCK, "table", "outs",
         "taps", "ns/sample", "cyc/sample", "cyc/tap", "setter cyc");
  const size_t counts[] = {16, 32, 64, 128, 256};
  for(size_t n : counts){
    char name[40];
    snprintf(name, sizeof(name), "scatter %zu taps 80ms", n);
    run(name, SCATTER, n, 1);
  }
  run("scatter 64 taps 80ms", SCATTER, 64, 2);
  run("room order 3", ROOM, 0, 1);
  run("room order 3", ROOM, 0, 2);
  run("room order 3, size fading", FADING, 0, 2);
  run("scatter 64 taps, 4 groups", SCATTER, 64, 1, 4);
  run("scatter 64 taps, 4 groups", SCATTER, 64, 2, 4);
  run("room order 3, 3 groups", ROOM, 0, 2, 3);
  run("room order 3, 3 groups, fading", FADING, 0, 2, 3);
  for(size_t n : counts){
    char name[40];
    snprintf(name, sizeof(name), "scatter %zu taps 80ms, blocked", n);
    run(name, SCATTER, n, 1, 0, true);
  }
  run("scatter 256 taps 80ms", SCATTER, 256, 2);
  run("scatter 256 taps 80ms, blocked", SCATTER, 256, 2, 0, true);
  run("scatter 256 taps, fading", SCATTER_FADING, 256, 2);
  run("scatter 256 taps, fading, blocked", SCATTER_FADING, 256, 2, 0, true);
  return 0;
}
