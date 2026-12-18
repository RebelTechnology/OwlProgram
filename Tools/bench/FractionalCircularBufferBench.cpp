/*
 * Host micro-benchmark: FractionalCircularBuffer::delay(in, out, len, begin, end),
 * the ramped read behind FastFractionalDelayProcessor::smooth(), on float and
 * int16_t lines of 8192 samples with 32-sample blocks.
 * Slow: 600 +- 400 samples at 0.3 Hz. Fast: a 64..3900-sample triangle stepping
 * 48 samples a block, so the read index runs back past 0 and on past the end.
 * Relative figures for one machine only; device cycles come from HIL
 * (TestPatches/FractionalDelayBench on the OWL).
 *
 * Build and run from the OwlProgram root, with Platforms/host.mk's Release flags:
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *       Tools/bench/FractionalCircularBufferBench.cpp -o /tmp/FractionalCircularBufferBench \
 *       && /tmp/FractionalCircularBufferBench
 */
#include <stdio.h>
#include <math.h>
#include <chrono>
#include "FractionalCircularBuffer.h"

static const size_t SIZE = 8192;
static const size_t BLOCK = 32;
static const size_t SAMPLES = 1 << 22;
static const int RUNS = 7; // the fastest run is reported
static double sink = 0;

template<typename T>
static double run(bool fast, float scale){
  FractionalCircularBuffer<T>* buf = FractionalCircularBuffer<T>::create(SIZE);
  T in[BLOCK], out[BLOCK];
  for(size_t i=0; i<BLOCK; ++i)
    in[i] = (T)(((float)((i*7919) % 113) / 113.0f - 0.5f) * scale);
  float phase = 0, tri = 64, step = 48;
  float d = fast ? 64 : 600;
  auto t0 = std::chrono::steady_clock::now();
  for(size_t k=0; k<SAMPLES/BLOCK; ++k){
    float next;
    if(fast){
      tri += step;
      if(tri >= 3900){
	tri = 3900;
	step = -step;
      }else if(tri <= 64){
	tri = 64;
	step = -step;
      }
      next = tri;
    }else{
      phase += 2*M_PI*0.3f*BLOCK/48000;
      if(phase > 2*M_PI)
	phase -= 2*M_PI;
      next = 600 + 400*sinf(phase);
    }
    buf->delay(in, out, BLOCK, d, next);
    d = next;
    sink += out[k % BLOCK];
  }
  auto t1 = std::chrono::steady_clock::now();
  FractionalCircularBuffer<T>::destroy(buf);
  return std::chrono::duration<double, std::nano>(t1 - t0).count() / SAMPLES;
}

template<typename T>
static void bench(const char* name, bool fast, float scale){
  double best = run<T>(fast, scale);
  for(int r=1; r<RUNS; ++r){
    double ns = run<T>(fast, scale);
    if(ns < best)
      best = ns;
  }
  printf("%-32s %6.2f ns/sample\n", name, best);
}

int main(){
  printf("size %zu, block %zu, best of %d runs of %zu samples\n", SIZE, BLOCK, RUNS, SAMPLES);
  bench<float>("float, slow (FdSlow)", false, 1);
  bench<float>("float, fast (FdFast)", true, 1);
  bench<int16_t>("int16_t, slow (FdShortSlow)", false, 32767);
  bench<int16_t>("int16_t, fast (FdShortFast)", true, 32767);
  return sink == 12345 ? 1 : 0;
}
