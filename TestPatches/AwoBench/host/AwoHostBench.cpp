/*
 * Host micro-benchmark for AntialiasedWavetableOscillator: the AwoBench
 * loads (4 voices, saw, fixed / FM / sweep, 256- and 2048-sample tables) at
 * 32-sample blocks, the heap they allocate, the time to build them, and
 * single-voice parts (one level alone, a crossfade of two, a new increment
 * every sample). Relative figures for one machine only; device cycles come
 * from the AwoBench patches (TestPatches/AwoBench/README.md).
 *
 * Build and run from the OwlProgram root, with the ARM build's flags:
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibraries/owl-dsp/src -ISource \
 *       -ITestPatches/AwoBench TestPatches/AwoBench/host/AwoHostBench.cpp \
 *       Libraries/owl-dsp/src/FloatArray.cpp Libraries/owl-dsp/src/basicmaths.c \
 *       Libraries/owl-dsp/src/fastpow.c Libraries/owl-dsp/src/fastlog.c -o /tmp/AwoHostBench
 *   /tmp/AwoHostBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <new>
#include <chrono>
#include <algorithm>
#include "AwoBench.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  fprintf(stderr, "assert: %s %s %d\n", msg, location, line);
  exit(1);
}

// live bytes: each block carries its size in front
static size_t allocated = 0;
void* operator new(size_t n){
  size_t* p = (size_t*)malloc(n + sizeof(max_align_t));
  if(!p)
    throw std::bad_alloc();
  *p = n;
  allocated += n;
  return (char*)p + sizeof(max_align_t);
}
void* operator new[](size_t n){
  return operator new(n);
}
void operator delete(void* p) noexcept {
  if(p){
    size_t* q = (size_t*)((char*)p - sizeof(max_align_t));
    allocated -= *q;
    free(q);
  }
}
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }

static const float SR = 48000;
static const size_t BLOCK = 32;
static const size_t BLOCKS = 1 << 17;
static const int RUNS = 9;
static volatile float sink = 0;

template<typename F>
static double nsPerBlock(F block){
  for(size_t k = 0; k < BLOCKS / 16; ++k)
    block();
  double runs[RUNS];
  for(int r = 0; r < RUNS; ++r){
    auto t0 = std::chrono::steady_clock::now();
    for(size_t k = 0; k < BLOCKS; ++k)
      block();
    auto t1 = std::chrono::steady_clock::now();
    runs[r] = std::chrono::duration<double, std::nano>(t1 - t0).count() / BLOCKS;
  }
  // the fastest run: the host is shared, and other loads only add time
  std::sort(runs, runs + RUNS);
  return runs[0];
}

static void load(const char* name, size_t size, AwoBench::Mode mode){
  FloatArray out = FloatArray::create(BLOCK);
  size_t before = allocated;
  auto t0 = std::chrono::steady_clock::now();
  AwoBench* bench = new AwoBench(SR, size, mode, BLOCK);
  auto t1 = std::chrono::steady_clock::now();
  size_t heap = allocated - before;
  double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
  double ns = nsPerBlock([&]{ bench->process(out); sink = sink + out[3]; });
  printf("%-14s %8.1f ns/block %8zu B heap %8.0f us build\n", name, ns, heap, us);
  delete bench;
  FloatArray::destroy(out);
}

/** One voice, 256-sample saw, at freq: per-sample generate(fm) if perSample */
static void part(const char* name, float freq, bool fmEverySample){
  FloatArray table = FloatArray::create(256);
  for(size_t i = 0; i < 256; ++i)
    table[i] = 2.0f * i / 256 - 1;
  AntialiasedWavetableOscillator osc(SR, table);
  osc.setFrequency(freq);
  FloatArray out = FloatArray::create(BLOCK);
  FloatArray fm = FloatArray::create(BLOCK);
  for(size_t i = 0; i < BLOCK; ++i) // a new increment every sample, within a few cents
    fm[i] = (i & 1 ? 1e-6f : -1e-6f) * (1 + i);
  double ns = fmEverySample ?
    nsPerBlock([&]{ osc.generate(out, fm); sink = sink + out[3]; }) :
    nsPerBlock([&]{ osc.generate(out); sink = sink + out[3]; });
  printf("%-30s %8.1f ns/block %6.2f ns/sample\n", name, ns, ns / BLOCK);
  FloatArray::destroy(out);
  FloatArray::destroy(fm);
  FloatArray::destroy(table);
}

int main(){
  load("AwoFix256", 256, AwoBench::FIX);
  load("AwoFix2048", 2048, AwoBench::FIX);
  load("AwoFm256", 256, AwoBench::FM);
  load("AwoFm2048", 2048, AwoBench::FM);
  load("AwoSweep256", 256, AwoBench::SWEEP);
  load("AwoSweep2048", 2048, AwoBench::SWEEP);
  // 256-sample saw: K_0 = 128, so 2 K_0 inc = 0.587 at 110 Hz (one level
  // alone) and 0.853 at 160 Hz (a crossfade of two levels)
  part("one level, 110 Hz", 110, false);
  part("crossfade, 160 Hz", 160, false);
  part("one level, new inc a sample", 110, true);
  part("crossfade, new inc a sample", 160, true);
  return 0;
}
