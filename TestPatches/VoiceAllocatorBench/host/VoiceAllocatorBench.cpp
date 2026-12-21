/*
 * Host micro-benchmark of the VoiceAllocator wrappers, the host side of the
 * VaGen1, VaGen4, VaMulti1 and VaMulti4 device patches (VaBench.h): ns per
 * 32-sample block, the minimum of 9 runs of 20000 blocks each. For relative
 * comparison on one machine only; device cycles come from the device patches.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (compile.mk). Put a directory holding another
 * VoiceAllocator.h first on the include path to measure that one instead:
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -DNDEBUG -ILibraries/owl-dsp/src -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h \
 *     TestPatches/VoiceAllocatorBench/host/VoiceAllocatorBench.cpp Libraries/owl-dsp/src/FloatArray.cpp \
 *     -o /tmp/VoiceAllocatorBench && /tmp/VoiceAllocatorBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include "../VaBench.h"

// FloatArray::noise() links to the device's PRNG; nothing here calls it
extern "C" float randf(){ return 0.5f; }

void assert_failed(const char* msg, const char* location, int line){
  fprintf(stderr, "%s: %s line %d\n", msg, location, line);
  abort();
}

AudioBuffer::~AudioBuffer(){}

class Buffer : public AudioBuffer {
  FloatArray channel[2];
public:
  Buffer(int size){
    channel[0] = FloatArray::create(size);
    channel[1] = FloatArray::create(size);
  }
  ~Buffer(){
    FloatArray::destroy(channel[0]);
    FloatArray::destroy(channel[1]);
  }
  FloatArray getSamples(int ch){ return channel[ch]; }
  int getChannels(){ return 2; }
  int getSize(){ return channel[0].getSize(); }
  void clear(){ channel[0].clear(); channel[1].clear(); }
};

AudioBuffer* AudioBuffer::create(int channels, int samples){
  return new Buffer(samples);
}

void AudioBuffer::destroy(AudioBuffer* buffer){
  delete buffer;
}

static const float SR = 48000;
static const int BLOCK = 32;
static const int BLOCKS = 20000;
static const int RUNS = 9;
static volatile float sink;

typedef std::chrono::steady_clock Clock;

static double gen(int chunks){
  double best = 1e30;
  for(int r=0; r<RUNS; ++r){
    VaGen* g = VaGen::create(BLOCK/chunks);
    vaHoldNotes(g, SR);
    Buffer out(BLOCK);
    FloatArray left = out.getSamples(0);
    Clock::time_point start = Clock::now();
    for(int b=0; b<BLOCKS; ++b){
      g->generate(left);
      out.getSamples(1).copyFrom(left);
      sink = left[BLOCK-1];
    }
    double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count()/BLOCKS;
    best = std::min(best, ns);
    vaDestroy(g);
  }
  return best;
}

static double multi(int chunks){
  double best = 1e30;
  for(int r=0; r<RUNS; ++r){
    VaMulti* m = VaMulti::create(2, BLOCK/chunks);
    vaHoldNotes(m, SR);
    Buffer io(BLOCK);
    io.clear();
    Clock::time_point start = Clock::now();
    for(int b=0; b<BLOCKS; ++b){
      m->process(io, io);
      sink = io.getSamples(1)[BLOCK-1];
      io.clear();
    }
    double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count()/BLOCKS;
    best = std::min(best, ns);
    vaDestroy(m);
  }
  return best;
}

int main(){
  double g1 = gen(1), g4 = gen(4), m1 = multi(1), m4 = multi(4);
  printf("VaGen1   %8.1f ns/block\n", g1);
  printf("VaGen4   %8.1f ns/block  %+.1f%% over VaGen1\n", g4, 100*(g4/g1 - 1));
  printf("VaMulti1 %8.1f ns/block\n", m1);
  printf("VaMulti4 %8.1f ns/block  %+.1f%% over VaMulti1\n", m4, 100*(m4/m1 - 1));
  return 0;
}
