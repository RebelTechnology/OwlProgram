/*
 * Host micro-benchmark: Freeze at block size 32, its gains settled and
 * fading (a fade longer than the run), through getGains, getHoldGains and
 * the process() summing junction; and a 4-line loop (DelayLine, integer
 * Allpass, Hadamard Mixer) with its feedback gains from Freeze against the
 * same loop with fixed gains. Prints ns and timestamp counter cycles (x86
 * only; the TSC runs at the nominal clock, not the boosted one) per sample.
 * Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/FreezeBench.cpp -o /tmp/FreezeBench && /tmp/FreezeBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "Freeze.h"
#include "Allpass.h"
#include "Mixer.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const size_t BLOCK = 32;
static const long SAMPLES = 1L << 22;
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(F f){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
#ifdef HAVE_TSC
    unsigned long long t0 = __rdtsc();
#endif
    for(long n = 0; n < SAMPLES; n += BLOCK)
      f();
#ifdef HAVE_TSC
    double cy = (double)(__rdtsc() - t0) / SAMPLES;
#else
    double cy = 0;
#endif
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    if(dt.count() / SAMPLES < c.ns){
      c.ns = dt.count() / SAMPLES;
      c.cycles = cy;
    }
  }
  return c;
}

static void print(const char* name, Cost c){
  printf("%-40s %10.3f %10.2f\n", name, c.ns, c.cycles);
}

/** A Freeze fading for the whole run, or settled (engaged and done) */
static Freeze* freezeFor(bool fading){
  Freeze* f = Freeze::create(fading ? (size_t)1 << 30 : 64, 0.9f);
  f->setFrozen(true);
  if(!fading)
    f->reset();
  return f;
}

static void gains(bool fading, bool hold){
  Freeze* f = freezeFor(fading);
  float c[BLOCK], g[BLOCK];
  Cost cost = best([&]{
    if(hold)
      f->getHoldGains(c, g, BLOCK);
    else
      f->getGains(c, g, BLOCK);
    sink = c[0] + g[BLOCK - 1];
  });
  char name[64];
  snprintf(name, sizeof(name), "%s %s", hold ? "getHoldGains" : "getGains", fading ? "fading" : "settled");
  print(name, cost);
  Freeze::destroy(f);
}

static void junction(bool fading){
  Freeze* f = freezeFor(fading);
  float x[BLOCK], y[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i){
    x[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
    y[i] = 0.0f;
  }
  Cost cost = best([&]{
    f->process(x, y, y, BLOCK);
    sink = y[0];
  });
  print(fading ? "process fading" : "process settled", cost);
  Freeze::destroy(f);
}

/** mode: 0 fixed gains (no Freeze), 1 Freeze settled, 2 Freeze fading */
static void loop(int mode){
  const size_t N = 4;
  static const int32_t delays[N] = {1031, 1327, 1523, 1871};
  static const int32_t ap[N] = {113, 163, 211, 257};
  DelayLine<NO_INTERPOLATION>* lines[N];
  Allpass<NO_INTERPOLATION>* allpasses[N];
  float buf[N][BLOCK];
  float* bufs[N];
  float base[N];
  for(size_t i = 0; i < N; ++i){
    lines[i] = DelayLine<NO_INTERPOLATION>::create(2048);
    allpasses[i] = Allpass<NO_INTERPOLATION>::create(DelayTime(ap[i], 0.0f), 0.6f);
    bufs[i] = buf[i];
    base[i] = 0.9f;
  }
  Mixer<N> mixer(MIXER_HADAMARD);
  Freeze* f = freezeFor(mode == 2);
  float in[BLOCK], out[BLOCK], c[BLOCK], s[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
  Cost cost = best([&]{
    if(mode){
      f->getHoldGains(c, s, BLOCK);
    }
    for(size_t i = 0; i < N; ++i){
      lines[i]->read(buf[i], BLOCK, DelayTime(delays[i] - (int32_t)BLOCK, 0.0f));
      allpasses[i]->process(buf[i], buf[i], BLOCK);
    }
    for(size_t n = 0; n < BLOCK; ++n)
      out[n] = 0.5f * (buf[0][n] + buf[1][n] + buf[2][n] + buf[3][n]);
    mixer.process(bufs, bufs, BLOCK);
    for(size_t i = 0; i < N; ++i){
      const float b = i & 1 ? -0.5f : 0.5f;
      if(mode){
        for(size_t n = 0; n < BLOCK; ++n)
          buf[i][n] = Freeze::feedbackGain(base[i], s[n]) * buf[i][n] + b * c[n] * in[n];
      }else{
        for(size_t n = 0; n < BLOCK; ++n)
          buf[i][n] = base[i] * buf[i][n] + b * in[n];
      }
      lines[i]->write(buf[i], BLOCK);
    }
    sink = out[0];
  });
  static const char* names[3] = {"4-line loop, fixed gains", "4-line loop, Freeze settled", "4-line loop, Freeze fading"};
  print(names[mode], cost);
  for(size_t i = 0; i < N; ++i){
    DelayLine<NO_INTERPOLATION>::destroy(lines[i]);
    Allpass<NO_INTERPOLATION>::destroy(allpasses[i]);
  }
  Freeze::destroy(f);
}

int main(){
  printf("block %d; per sample (one frame of the loop)\n", (int)BLOCK);
  printf("%-40s %10s %10s\n", "case", "ns", "cycles");
  gains(false, false);
  gains(true, false);
  gains(false, true);
  gains(true, true);
  junction(false);
  junction(true);
  loop(0);
  loop(1);
  loop(2);
  return 0;
}
