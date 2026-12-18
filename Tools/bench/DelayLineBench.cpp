/*
 * Host micro-benchmark: DelayLine against InterpolatingCircularFloatBuffer.
 * Relative figures for one machine only; device cycles come from HIL.
 *
 * Build and run from the OwlProgram root, with Platforms/host.mk's Release flags:
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *       Tools/bench/DelayLineBench.cpp -o /tmp/DelayLineBench && /tmp/DelayLineBench
 */
#include <stdio.h>
#include <chrono>
#include "DelayLine.h"
#include "InterpolatingCircularBuffer.h"

static const size_t BLOCK = 64;
static const size_t SAMPLES = 1 << 24;
static float sink = 0;

template<typename F>
static void bench(const char* name, F block){
  float in[BLOCK], out[BLOCK];
  for(size_t i=0; i<BLOCK; ++i)
    in[i] = (float)((i*7919) % 113) / 113.0f - 0.5f;
  for(size_t k=0; k<SAMPLES/BLOCK/16; ++k) // warm up
    block(in, out, k);
  auto t0 = std::chrono::steady_clock::now();
  for(size_t k=0; k<SAMPLES/BLOCK; ++k){
    block(in, out, k);
    sink += out[k % BLOCK];
  }
  auto t1 = std::chrono::steady_clock::now();
  double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / SAMPLES;
  printf("%-52s %6.2f ns/sample\n", name, ns);
}

template<InterpolationMethod im>
static void icfb(const char* name, size_t size, bool ramp){
  auto* buf = InterpolatingCircularFloatBuffer<im>::create(size);
  if(ramp)
    bench(name, [buf](float* in, float* out, size_t k){
      float d = 30000.25f + (k & 63);
      buf->delay(in, out, BLOCK, d, d + 1);
    });
  else
    bench(name, [buf](float* in, float* out, size_t){
      buf->delay(in, out, BLOCK, 30000.25f);
    });
  InterpolatingCircularFloatBuffer<im>::destroy(buf);
}

template<InterpolationMethod im>
static void line(const char* name, size_t size, bool ramp){
  auto* dl = DelayLine<im>::create(size);
  if(ramp)
    bench(name, [dl](float* in, float* out, size_t k){
      DelayTime d(30000 + (int32_t)(k & 63), 0.25f);
      dl->process(in, out, BLOCK, d, DelayTime(d.samples + 1, d.fraction));
    });
  else
    bench(name, [dl](float* in, float* out, size_t){
      dl->process(in, out, BLOCK, DelayTime(30000, 0.25f));
    });
  DelayLine<im>::destroy(dl);
}

int main(){
  printf("block %zu, delay ~30000.25, %zu samples per case\n", BLOCK, SAMPLES);
  icfb<LINEAR_INTERPOLATION>("InterpolatingCircularFloatBuffer linear, 96000", 96000, false);
  icfb<LINEAR_INTERPOLATION>("InterpolatingCircularFloatBuffer linear, 65536", 65536, false);
  icfb<HERMITE_INTERPOLATION>("InterpolatingCircularFloatBuffer Hermite, 96000", 96000, false);
  icfb<HERMITE_INTERPOLATION>("InterpolatingCircularFloatBuffer Hermite, 65536", 65536, false);
  icfb<LINEAR_INTERPOLATION>("InterpolatingCircularFloatBuffer linear ramp, 65536", 65536, true);
  icfb<HERMITE_INTERPOLATION>("InterpolatingCircularFloatBuffer Hermite ramp, 65536", 65536, true);
  line<NO_INTERPOLATION>("DelayLine integer, 65536", 65536, false);
  line<LINEAR_INTERPOLATION>("DelayLine linear, 65536", 65536, false);
  line<HERMITE_INTERPOLATION>("DelayLine Hermite, 65536", 65536, false);
  line<LAGRANGE3_INTERPOLATION>("DelayLine Lagrange-3, 65536", 65536, false);
  line<THIRAN_INTERPOLATION>("DelayLine Thiran, 65536", 65536, false);
  line<LINEAR_INTERPOLATION>("DelayLine linear ramp, 65536", 65536, true);
  line<HERMITE_INTERPOLATION>("DelayLine Hermite ramp, 65536", 65536, true);
  line<LAGRANGE3_INTERPOLATION>("DelayLine Lagrange-3 ramp, 65536", 65536, true);
  line<THIRAN_INTERPOLATION>("DelayLine Thiran ramp, 65536", 65536, true);
  line<HERMITE_INTERPOLATION>("DelayLine Hermite, 2^21 (8 MB)", 1 << 21, false);
  printf("(checksum %g)\n", sink);
  return 0;
}
