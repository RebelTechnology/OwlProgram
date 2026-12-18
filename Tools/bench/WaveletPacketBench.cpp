/*
 * Host micro-benchmark: WaveletPacket (WaveletPacket.h) at block size 32,
 * analysis, modification and synthesis together, at depths 1 to 10 on the
 * default frame (the larger of 2^D and 64) and on four times it, with the
 * coefficients untouched, under gains, scrambled, and at noise 1; and one
 * split and merge level alone (depth 1 on a 1024-sample frame), against an
 * inline eight-tap FIR for scale. Prints ns per sample and, on x86-64, TSC
 * cycles per sample, in total and per level (the TSC counts at its nominal
 * rate, not the core clock, so treat the cycles as a scaled ns figure).
 * Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/WaveletPacketBench.cpp \
 *     -o /tmp/WaveletPacketBench && /tmp/WaveletPacketBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif
#include "WaveletPacket.h"

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 40;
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

// the best of five runs of SAMPLES samples of block(in, out), per sample,
// on noise that repeats every 3 blocks
template<class F>
static Cost perSample(F block){
  static float in[3][BLOCK], out[BLOCK];
  uint32_t s = 1;
  for(size_t b = 0; b < 3; ++b)
    for(size_t i = 0; i < BLOCK; ++i){
      s = s * 1664525u + 1013904223u;
      in[b][i] = 0.5f * (int32_t)s / 2147483648.0f;
    }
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

static void row(const char* name, size_t depth, size_t frame, Cost c){
  printf("%-30s %5zu %6zu %10.3f %12.2f %12.2f\n", name, depth, frame, c.ns, c.cycles, c.cycles / depth);
}

int main(){
  printf("%-30s %5s %6s %10s %12s %12s\n", "wavelet packet (block 32)", "depth", "frame",
         "ns/sample", "TSC/sample", "TSC/level");
  static float h[8] = {0.23f, 0.71f, 0.63f, -0.03f, -0.19f, 0.03f, 0.03f, -0.01f};
  static float z[BLOCK + 7];
  auto fir = [](float* in, float* out){
    memcpy(z + 7, in, BLOCK * sizeof(float));
    for(size_t i = 0; i < BLOCK; ++i){
      float acc = 0;
      for(size_t k = 0; k < 8; ++k)
        acc += h[k] * z[i + 7 - k];
      out[i] = acc;
    }
    memcpy(z, z + BLOCK, 7 * sizeof(float));
  };
  row("8-tap FIR, inline", 1, 0, perSample(fir));
  {
    WaveletPacket* wp = WaveletPacket::create(SR, 1, 1024);
    row("one level, split and merge", 1, wp->getFrameSize(),
        perSample([wp](float* in, float* out){ wp->process(in, out, BLOCK); }));
    WaveletPacket::destroy(wp);
  }
  for(size_t mult = 1; mult <= 4; mult *= 4){
    for(size_t depth = 1; depth <= WaveletPacket::MAX_DEPTH; ++depth){
      size_t frame = mult * max((size_t)1 << depth, WaveletPacket::DEFAULT_FRAME);
      WaveletPacket* wp = WaveletPacket::create(SR, depth, frame);
      row("untouched", depth, frame, perSample([wp](float* in, float* out){ wp->process(in, out, BLOCK); }));
      if(mult == 1 && (depth == 3 || depth == 5 || depth == 8)){
        wp->setGains(0.5f);
        row("gains", depth, frame, perSample([wp](float* in, float* out){ wp->process(in, out, BLOCK); }));
        wp->setGains(1);
        wp->scramble(7);
        row("scrambled", depth, frame, perSample([wp](float* in, float* out){ wp->process(in, out, BLOCK); }));
        wp->unscramble();
        wp->setNoise(1);
        row("noise 1", depth, frame, perSample([wp](float* in, float* out){ wp->process(in, out, BLOCK); }));
      }
      WaveletPacket::destroy(wp);
    }
  }
  return 0;
}
