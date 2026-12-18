/*
 * Host micro-benchmark: the DrumVoices.h voices at block size 32 and 128,
 * each retriggered every 0.25 s so that its envelopes stay live (BassDrum808
 * with bend, BassDrum909 with drive, SnareDrum, HiHat open, Clap, Tom of 6
 * and 12 modes with a pitch drop, TunedDrum gliding with drive), and a
 * Ratchet roll rendering a HiHat. Prints ns and timestamp counter cycles
 * (x86 only; the TSC runs at the nominal clock, not the boosted one) per
 * sample. Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/DrumVoicesBench.cpp -o /tmp/DrumVoicesBench && /tmp/DrumVoicesBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "DrumVoices.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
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

static void print(const char* what, size_t block, Cost c){
  printf("%-24s %6zu %12.2f %14.1f\n", what, block, c.ns, c.cycles);
}

// the voice retriggered every 0.25 s, trigger(v) called with the voice
template<class V, class T>
static Cost run(V& v, size_t block, long samples, T trigger){
  static float out[128];
  long n = samples / block * block;
  long every = (long)(SR / 4) / block;
  return best(n, [&]{
    long k = 0;
    for(long i = 0; i < n; i += block, ++k){
      if(k % every == 0)
        trigger(v);
      v.process(out, block);
      sink = out[0];
    }
  });
}

int main(){
  const long samples = 2000000;
  printf("%-24s %6s %12s %14s\n", "voice", "block", "ns/smp", "cycles/smp");
  for(size_t block : {(size_t)32, (size_t)128}){
    BassDrum808 b8(SR);
    b8.setBend(0.2f);
    print("BassDrum808", block, run(b8, block, samples, [](BassDrum808& v){ v.trigger(1); }));
    BassDrum909 b9(SR);
    b9.setDrive(0.5f);
    print("BassDrum909, drive", block, run(b9, block, samples, [](BassDrum909& v){ v.trigger(1); }));
    SnareDrum sn(SR);
    print("SnareDrum", block, run(sn, block, samples, [](SnareDrum& v){ v.trigger(1); }));
    HiHat hh(SR);
    hh.setLowBand(3440, 1.5f, 0.5f);
    print("HiHat, open", block, run(hh, block, samples, [](HiHat& v){ v.trigger(1, true); }));
    Clap cp(SR);
    print("Clap", block, run(cp, block, samples, [](Clap& v){ v.trigger(1); }));
    for(size_t modes : {(size_t)6, (size_t)12}){
      Tom* tom = Tom::create(SR, modes, 128);
      char what[32];
      snprintf(what, sizeof(what), "Tom, %zu modes", modes);
      print(what, block, run(*tom, block, samples, [](Tom& v){ v.trigger(1); }));
      Tom::destroy(tom);
    }
    TunedDrum td(SR);
    td.setGlide(0.1f);
    td.setDrive(0.5f);
    print("TunedDrum, glide", block, run(td, block, samples, [](TunedDrum& v){
      static int k = 0;
      v.noteOn((++k & 1) ? 55.0f : 82.4f, 1);
    }));
    Ratchet r(SR);
    r.setTempo(120, 8);
    HiHat rh(SR);
    {
      static float out[128];
      long n = samples / block * block;
      long every = (long)(SR / 4) / block;
      print("Ratchet into HiHat", block, best(n, [&]{
        long k = 0;
        for(long i = 0; i < n; i += block, ++k){
          if(k % every == 0)
            r.start(4, 1, 0.4f);
          r.render(rh, out, block);
          sink = out[0];
        }
      }));
    }
  }
  return 0;
}
