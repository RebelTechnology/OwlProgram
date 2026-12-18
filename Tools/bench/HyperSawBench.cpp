/*
 * Host micro-benchmark: HyperSaw (HyperSaw.h) at block size 32, at each
 * BlepOsc quality, at 440 Hz and 4 kHz, against one BlepOsc saw at the same
 * quality: the JP mode plain, with drift, and with drift and the tracking
 * high-pass; the VIRUS mode at density 0 (one saw), 0.5 (five) and 1
 * (nine), then at density 1 with the subs at 0.5, and with drift and the
 * high-pass too. Prints ns and timestamp counter cycles (x86 only; the TSC runs at
 * the nominal clock, not the boosted one) per sample, and the cost in BlepOsc
 * saws (HyperSaw over one saw).
 *
 * Device estimate: that ratio times owl-fx-kb 14's BlepOsc estimate, 20 to
 * 40 Cortex-M7 cycles a sample, gives the voice's Genius cost against its
 * 10,000 cycles a sample at 48 kHz; the Alchemist (Cortex-M4, no cache, a
 * single-issue pipeline) is taken at 1.5 times the M7 cycles, against
 * 3,500. Printed as % of each, per HyperSaw voice. The ratio runs above 7
 * on a host: one saw's wraps are predictable to its branch predictor, seven
 * at random phases are not (seven BlepOscs run on their own at random
 * phases cost about as much as the HyperSaw), so the estimate leans high
 * for the M7's simpler predictor. Estimates only: device
 * CPU comes from HIL. The best of 25 short runs, to ride out a loaded host.
 *
 * Build and run from the OwlProgram directory, at the device build's -O3
 * (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/HyperSawBench.cpp -o /tmp/HyperSawBench && /tmp/HyperSawBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "HyperSaw.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const double M7_SAW_LO = 20, M7_SAW_HI = 40;
static const double M4_FACTOR = 1.5;
static const double GENIUS_CYCLES = 10000, ALCHEMIST_CYCLES = 3500;
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(long count, F f){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < 25; ++rep){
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
  const long samples = 96000 / BLOCK * BLOCK;
  float out[BLOCK];
  const char* qualities[] = {"naive", "2-point", "4-point"};
  const char* modes[] = {"plain", "drift", "drift+HPF", "V d0", "V d.5", "V d1", "V d1+sub", "V all"};
  const int MODES = sizeof(modes) / sizeof(modes[0]);
  const float freqs[] = {440, 4000};
  printf("%-8s %-10s %-6s %10s %12s %8s %18s %18s\n", "quality", "mode", "Hz", "ns/smp",
         "cycles/smp", "saws", "Genius %/voice", "Alchemist %/voice");
  for(float f : freqs)
    for(int q = 0; q < 3; ++q){
      BlepOsc* one = BlepOsc::create(f, SR);
      one->setQuality((BlepOsc::Quality)q);
      Cost saw = best(samples, [&]{
        for(long i = 0; i < samples; i += BLOCK){
          one->generate(FloatArray(out, BLOCK));
          sink = out[0];
        }
      });
      BlepOsc::destroy(one);
      printf("%-8s %-10s %-6.0f %10.3f %12.2f %8s\n", qualities[q], "BlepOsc", f, saw.ns, saw.cycles, "1");
      for(int m = 0; m < MODES; ++m){
        HyperSaw* hs = HyperSaw::create(SR, BLOCK, 1);
        hs->setQuality((BlepOsc::Quality)q);
        hs->setFrequency(f);
        hs->setDetune(0.6f);
        hs->setMix(0.75f);
        if(m >= 3){
          hs->setMode(HyperSaw::VIRUS);
          hs->setDensity(m == 3 ? 0 : m == 4 ? 0.5f : 1);
          hs->setSubLevel(m >= 6 ? 0.5f : 0);
        }
        if(m == 1 || m == 2 || m == 7)
          hs->setDrift(5, 1);
        hs->setHighPass(m == 2 || m == 7);
        Cost c = best(samples, [&]{
          for(long i = 0; i < samples; i += BLOCK){
            hs->generate(FloatArray(out, BLOCK));
            sink = out[0];
          }
        });
        double saws = c.ns / saw.ns;
        printf("%-8s %-10s %-6.0f %10.3f %12.2f %8.2f %8.1f to %5.1f %8.1f to %5.1f\n", qualities[q], modes[m], f,
               c.ns, c.cycles, saws,
               100 * saws * M7_SAW_LO / GENIUS_CYCLES, 100 * saws * M7_SAW_HI / GENIUS_CYCLES,
               100 * saws * M7_SAW_LO * M4_FACTOR / ALCHEMIST_CYCLES,
               100 * saws * M7_SAW_HI * M4_FACTOR / ALCHEMIST_CYCLES);
        HyperSaw::destroy(hs);
      }
    }
  return 0;
}
