/*
 * Host micro-benchmark: ModalBank (ModalBank.h) at block size 32 and 128,
 * mono in, stereo out, for 16 to 1024 modes, steady and with a table change
 * every block (always ramping); also the cost of setModes() and setPlate()
 * per mode. Prints ns and timestamp counter cycles (x86 only; the TSC runs
 * at the nominal clock, not the boosted one) per mode per sample.
 * Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/ModalBankBench.cpp -o /tmp/ModalBankBench && /tmp/ModalBankBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "ModalBank.h"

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

static void table(ModalMode* t, size_t modes, float scale){
  for(size_t k = 0; k < modes; ++k)
    t[k] = {scale * (40.0f + 18.0f * k), 1.0f + 0.002f * k, 1, 0.01f, -0.01f};
}

int main(){
  const size_t counts[] = {16, 64, 256, 1024};
  const size_t blocks[] = {32, 128};
  printf("%-6s %-6s %-8s %12s %16s\n", "modes", "block", "mode", "ns/mode/smp", "cycles/mode/smp");
  for(size_t block : blocks){
    float in[128], l[128], r[128];
    for(size_t i = 0; i < block; ++i)
      in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
    for(size_t modes : counts){
      ModalBank* bank = ModalBank::create(SR, modes);
      ModalMode* a = new ModalMode[modes];
      ModalMode* b = new ModalMode[modes];
      table(a, modes, 1);
      table(b, modes, 1.01f);
      bank->setModes(a, modes);
      bank->reset();
      const long samples = (long)(4e7 / modes) / block * block;
      Cost steady = best(samples * modes, [&]{
        for(long i = 0; i < samples; i += block){
          bank->process(in, l, r, block);
          sink = l[0];
        }
      });
      // a change before every block: setModes' design, then a ramped block
      Cost ramp = best(samples / 8 * modes, [&, k = 0L]() mutable {
        for(long i = 0; i < samples / 8; i += block){
          bank->setModes(k++ & 1 ? a : b, modes);
          bank->process(in, l, r, block);
          sink = l[0];
        }
      });
      printf("%-6zu %-6zu %-8s %12.3f %16.2f\n", modes, block, "steady", steady.ns, steady.cycles);
      printf("%-6zu %-6zu %-8s %12.3f %16.2f\n", modes, block, "ramping", ramp.ns, ramp.cycles);
      delete[] a;
      delete[] b;
      ModalBank::destroy(bank);
    }
  }

  const size_t modes = 1024;
  ModalBank* bank = ModalBank::create(SR, modes);
  ModalMode* a = new ModalMode[modes];
  table(a, modes, 1);
  const long designs = 200;
  Cost set = best(designs * modes, [&]{
    for(long i = 0; i < designs; ++i){
      a[0].frequency = 40.0f + (i & 1);
      bank->setModes(a, modes);
    }
  });
  PlateModel p;
  Cost plate = best(designs * modes, [&]{
    for(long i = 0; i < designs; ++i){
      p.thickness = i & 1 ? 0.0005f : 0.0006f;
      bank->setPlate(p);
    }
  });
  printf("%-30s %12s %16s\n", "setter (1024 modes)", "ns/mode", "cycles/mode");
  printf("%-30s %12.1f %16.0f\n", "setModes", set.ns, set.cycles);
  printf("%-30s %12.1f %16.0f\n", "setPlate", plate.ns, plate.cycles);
  printf("setPlate: %zu modes, %.1f to %.1f Hz\n", bank->getModeCount(),
         bank->getFrequency(0), bank->getFrequency(bank->getModeCount() - 1));
  delete[] a;
  ModalBank::destroy(bank);
  return 0;
}
