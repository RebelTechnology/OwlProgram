/*
 * Host micro-benchmark: PhaseVocoder (PhaseVocoder.h) at N = 1024, hop 256,
 * block size 32, in each mode: identity (ratio 1), pitch shift (ratio 1.5),
 * freeze, blur (0.2 s), morph (0.4 against a capture) and pitch shift with
 * blur; on a 20-partial 110 Hz harmonic tone and on white noise (the most
 * peaks, so the most per-peak work). Against it, the transforms alone: a
 * FastFourierTransform fft and ifft of the same size per hop.
 *
 * Prints ns and timestamp counter cycles (x86 only; the TSC runs at the
 * nominal clock, not the boosted one) per sample, and the peaks in the last
 * frame. The host transform is KissFFT, the device's CMSIS arm_rfft_fast_f32:
 * the transforms' row is what to take out of the others before comparing
 * with a device estimate. Relative figures for one machine only: device CPU
 * comes from HIL. The best of 15 short runs, to ride out a loaded host.
 *
 * Build and run from the OwlProgram directory, at the device build's -O3:
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibSource -ISource \
 *     -ILibraries -ILibraries/KissFFT Tools/bench/PhaseVocoderBench.cpp \
 *     LibSource/FastFourierTransform.cpp LibSource/FloatArray.cpp \
 *     LibSource/ComplexFloatArray.cpp Libraries/KissFFT/kiss_fft.c \
 *     -o /tmp/PhaseVocoderBench && /tmp/PhaseVocoderBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "PhaseVocoder.h"

// FloatArray::noise() links to the device's PRNG; nothing here calls it
extern "C" float randf(){ return 0.5f; }

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const size_t LEN = 96000;
static float signal[LEN];
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(long count, F f, int reps = 15){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < reps; ++rep){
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

int main(){
  float out[BLOCK];
  printf("%-22s %-6s %10s %12s %6s\n", "mode", "input", "ns/smp", "cycles/smp", "peaks");
  for(int input = 0; input < 2; ++input){
    uint32_t state = 1;
    for(size_t n = 0; n < LEN; ++n){
      if(input == 0){
        float x = 0;
        for(int h = 1; h <= 20; ++h)
          x += sinf(2 * float(M_PI) * 110 * h * (float)(n % 48000) / SR) / h;
        signal[n] = 0.2f * x;
      }else{
        state = state * 1664525u + 1013904223u;
        signal[n] = 0.5f * (float)(int32_t)state / 2147483648.0f;
      }
    }
    const char* inputName = input ? "noise" : "tone";
    {
      FastFourierTransform* fft = FastFourierTransform::create(1024);
      FloatArray frame = FloatArray::create(1024);
      ComplexFloatArray spectrum = ComplexFloatArray::create(1024);
      Cost c = best(LEN, [&]{
        for(size_t n = 0; n + 1024 <= LEN; n += 256){
          frame.copyFrom(FloatArray(signal + n, 1024));
          fft->fft(frame, spectrum);
          fft->ifft(spectrum, frame);
          sink = frame[0];
        }
      });
      printf("%-22s %-6s %10.3f %12.2f %6s\n", "fft + ifft per hop", inputName, c.ns, c.cycles, "");
      FastFourierTransform::destroy(fft);
      FloatArray::destroy(frame);
      ComplexFloatArray::destroy(spectrum);
    }
    const char* names[] = {"identity", "pitch 1.5", "freeze", "blur 0.2 s", "morph 0.4", "pitch 1.5 + blur"};
    for(int mode = 0; mode < 6; ++mode){
      PhaseVocoder* pv = PhaseVocoder::create(SR);
      auto setup = [&]{
        pv->reset();
        pv->setRatio(mode == 1 || mode == 5 ? 1.5f : 1.0f);
        pv->setBlur(mode == 3 || mode == 5 ? 0.2f : 0.0f);
        pv->setFrozen(false);
        pv->setMorph(0);
        // a capture of the input's first frames for freeze and morph
        for(size_t n = 0; n < 2048; n += BLOCK){
          if(n == 1024 && mode == 2)
            pv->setFrozen(true);
          if(n == 1024 && mode == 4)
            pv->capture();
          pv->process(FloatArray(signal + n, BLOCK), FloatArray(out, BLOCK));
        }
        if(mode == 4)
          pv->setMorph(0.4f);
      };
      // setup()'s 2048 samples are counted in
      Cost c = best(LEN + 2048, [&]{
        setup();
        for(size_t n = 0; n < LEN; n += BLOCK){
          pv->process(FloatArray(signal + n, BLOCK), FloatArray(out, BLOCK));
          sink = out[0];
        }
      });
      printf("%-22s %-6s %10.3f %12.2f %6zu\n", names[mode], inputName, c.ns, c.cycles, pv->getPeakCount());
      PhaseVocoder::destroy(pv);
    }
  }
  return 0;
}
