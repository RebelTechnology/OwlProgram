/*
 * Host micro-benchmark: Diffuser<N> (Luff's cascade, 1 to 4 stages of 20, 40,
 * 80 and 160 ms) and AllpassFDN<N> (Hadamard and Householder), N = 2, 4 and
 * 8, at 48 kHz. Prints ns and cycles per sample, one sample being a frame of
 * N channels, for two uses:
 *   block  process(inputs, outputs, 32) on N channel buffers
 *   frame  process(in, out) per frame
 * Cycles are the x86 time-stamp counter's (nominal clock, not the core's
 * boosted one); elsewhere the column is 0. Relative figures for one machine
 * only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/DiffuserBench.cpp \
 *     -o /tmp/DiffuserBench && /tmp/DiffuserBench
 */
#include <stdio.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
static unsigned long long cycles(){ return __rdtsc(); }
#else
static unsigned long long cycles(){ return 0; }
#endif
#include "Diffuser.h"

static const float SR = 48000;
static const int BLOCK = 32;
static const long SAMPLES = 1L << 21;

static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost perSample(F f){
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    unsigned long long c0 = cycles();
    for(long i = 0; i < SAMPLES; i += BLOCK)
      f();
    unsigned long long c1 = cycles();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    if(dt.count() / SAMPLES < best.ns)
      best = {dt.count() / SAMPLES, (double)(c1 - c0) / SAMPLES};
  }
  return best;
}

template<size_t N, class D>
static void row(const char* name, D* d){
  float frame[N];
  float buf[N][BLOCK];
  float* ch[N];
  for(size_t i = 0; i < N; ++i){
    frame[i] = 1.0f / (i + 1);
    for(int n = 0; n < BLOCK; ++n)
      buf[i][n] = (float)((i * 31 + n * 7) % 13) / 13.0f - 0.5f;
    ch[i] = buf[i];
  }
  Cost block = perSample([&]{
    d->process(ch, ch, BLOCK);
    sink = buf[0][0];
  });
  Cost perFrame = perSample([&]{
    for(int n = 0; n < BLOCK; ++n){
      frame[0] += 1e-3f;
      d->process(frame, frame);
    }
    sink = frame[0];
  });
  printf("%-28s %3d %9.2f %9.1f %9.2f %9.1f\n", name, (int)N,
         block.ns, block.cycles, perFrame.ns, perFrame.cycles);
}

template<size_t N>
static void rows(){
  static const char* NAMES[] = {"Diffuser 1 stage", "Diffuser 2 stages", "Diffuser 3 stages", "Diffuser 4 stages"};
  Diffuser<N>* d = Diffuser<N>::create(4, 0.020f * SR, 2.0f);
  for(size_t k = 1; k <= 4; ++k){
    d->setStages(k);
    row<N>(NAMES[k - 1], d);
  }
  Diffuser<N>::destroy(d);
  AllpassFDN<N>* h = AllpassFDN<N>::create(0.003f * SR, 0.030f * SR, 0.6f, MIXER_HADAMARD);
  row<N>("AllpassFDN hadamard", h);
  AllpassFDN<N>::destroy(h);
  AllpassFDN<N>* o = AllpassFDN<N>::create(0.003f * SR, 0.030f * SR, 0.6f, MIXER_HOUSEHOLDER);
  row<N>("AllpassFDN householder", o);
  AllpassFDN<N>::destroy(o);
}

int main(){
  printf("%-28s %3s %9s %9s %9s %9s\n", "diffuser", "N", "block ns", "block cyc", "frame ns", "frame cyc");
  rows<2>();
  rows<4>();
  rows<8>();
  return 0;
}
