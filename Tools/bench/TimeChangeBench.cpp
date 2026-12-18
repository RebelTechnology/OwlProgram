/*
 * Host micro-benchmark: TimeChange read modes against a plain DelayLine read
 * and CrossFadingCircularBuffer (which crossfades every block). Relative
 * figures for one machine only; device cycles come from HIL.
 *
 * Build and run from the OwlProgram root, with Platforms/host.mk's Release flags:
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *       Tools/bench/TimeChangeBench.cpp LibSource/FloatArray.cpp \
 *       -o /tmp/TimeChangeBench && /tmp/TimeChangeBench
 */
#include <stdio.h>
#include <chrono>
#include "TimeChange.h"
#include "FloatArray.h"
#include "CrossFadingCircularBuffer.h"

static const size_t BLOCK = 64;
static const size_t SAMPLES = 1 << 22;
static const size_t LINE = 65536;
static float sink = 0;

// FloatArray and CrossFadingCircularBuffer assert through the firmware's handler
void assert_failed(const char* msg, const char* location, int line){
  fprintf(stderr, "assert: %s (%s:%d)\n", msg, location, line);
  abort();
}

template<typename F>
static void bench(const char* name, F block){
  float in[BLOCK], out[BLOCK];
  for(size_t i=0; i<BLOCK; ++i)
    in[i] = (float)((i*7919) % 113) / 113.0f - 0.5f;
  for(size_t k=0; k<SAMPLES/BLOCK/16; ++k) // warm up
    block(in, out, k);
  // the best of 5 runs, so other load on the machine counts less
  double ns = 1e30;
  for(int rep=0; rep<5; ++rep){
    auto t0 = std::chrono::steady_clock::now();
    for(size_t k=0; k<SAMPLES/BLOCK; ++k){
      block(in, out, k);
      sink += out[k % BLOCK];
    }
    auto t1 = std::chrono::steady_clock::now();
    double run = std::chrono::duration<double, std::nano>(t1 - t0).count() / SAMPLES;
    if(run < ns)
      ns = run;
  }
  printf("%-56s %6.2f ns/sample\n", name, ns);
}

/** A new target every `every` blocks, alternating between two delays ~30000 */
template<InterpolationMethod im>
static void change(const char* name, TimeChangeMode mode, CrossfadeLaw law, size_t every){
  auto* line = DelayLine<im>::create(LINE);
  auto* tc = TimeChange<im>::create(BLOCK, mode, 2400);
  tc->setFadeLaw(law);
  tc->setGlideRate(0.125f);
  tc->reset(DelayTime(30000, 0.25f));
  bench(name, [line, tc, every](float* in, float* out, size_t k){
    if(every && k % every == 0)
      tc->setDelay(DelayTime((k / every) & 1 ? 31000 : 30000, 0.25f));
    tc->process(*line, in, out, BLOCK);
  });
  TimeChange<im>::destroy(tc);
  DelayLine<im>::destroy(line);
}

int main(){
  printf("block %zu, delay ~30000.25, line %zu, fade 2400, %zu samples per run, best of 5\n",
         BLOCK, LINE, SAMPLES);
  {
    auto* line = DelayLine<LINEAR_INTERPOLATION>::create(LINE);
    bench("DelayLine linear (one read)", [line](float* in, float* out, size_t){
      line->process(in, out, BLOCK, DelayTime(30000, 0.25f));
    });
    DelayLine<LINEAR_INTERPOLATION>::destroy(line);
  }
  {
    auto* buf = CrossFadingCircularFloatBuffer::create(LINE, BLOCK);
    bench("CrossFadingCircularBuffer (fades every block)", [buf](float* in, float* out, size_t k){
      buf->delay(in, out, BLOCK, 30000 + (int)(k & 1));
    });
    CrossFadingCircularFloatBuffer::destroy(buf);
  }
  change<LINEAR_INTERPOLATION>("TimeChange XFADE linear, settled", TIMECHANGE_XFADE, XFADE_EQUAL_POWER, 0);
  change<LINEAR_INTERPOLATION>("TimeChange XFADE linear, always fading, equal power", TIMECHANGE_XFADE, XFADE_EQUAL_POWER, 38);
  change<LINEAR_INTERPOLATION>("TimeChange XFADE linear, always fading, equal gain", TIMECHANGE_XFADE, XFADE_EQUAL_GAIN, 38);
  change<LINEAR_INTERPOLATION>("TimeChange XFADE linear, always fading, linear law", TIMECHANGE_XFADE, XFADE_LINEAR, 38);
  change<NO_INTERPOLATION>("TimeChange XFADE integer, always fading, equal power", TIMECHANGE_XFADE, XFADE_EQUAL_POWER, 38);
  change<HERMITE_INTERPOLATION>("TimeChange XFADE Hermite, always fading, equal power", TIMECHANGE_XFADE, XFADE_EQUAL_POWER, 38);
  change<LINEAR_INTERPOLATION>("TimeChange GLIDE linear, settled", TIMECHANGE_GLIDE, XFADE_EQUAL_POWER, 0);
  change<LINEAR_INTERPOLATION>("TimeChange GLIDE linear, always moving", TIMECHANGE_GLIDE, XFADE_EQUAL_POWER, 125);
  change<HERMITE_INTERPOLATION>("TimeChange GLIDE Hermite, always moving", TIMECHANGE_GLIDE, XFADE_EQUAL_POWER, 125);
  printf("(checksum %g)\n", sink);
  return 0;
}
