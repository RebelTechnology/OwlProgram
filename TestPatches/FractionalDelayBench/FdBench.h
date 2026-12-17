#ifndef __FdBench_h__
#define __FdBench_h__

/*
 * Device cycle benchmark of the ramped fractional delay read: one 8192-sample
 * FractionalCircularBuffer on the left channel, its delay ramped every block
 * with FractionalCircularBuffer::delay(in, out, len, begin, end), the call
 * behind FastFractionalDelayProcessor::smooth().
 *
 * Slow: a chorus, 600 +- 400 samples at 0.3 Hz, the read index moving by less
 * than a sample per sample. Fast: a 64..3900-sample triangle stepping 48
 * samples a block, more than a 32-sample block, so ramped reads land before
 * index 0 and past the end of the buffer.
 *
 * The DWT cycle counter is read at the top and bottom of processAudio(); every
 * 512 blocks the debug message (CC 67 value 0x22) shows
 * "CYC <mean cycles per block> <heap bytes>", the heap being what the patch holds
 * after construction. Take the median of several such means.
 *
 * Build: make PATCHSOURCE=TestPatches/FractionalDelayBench PATCHNAME=FdSlow
 * (FdFast, FdShortSlow, FdShortFast), with the platform as usual.
 */

#include "Patch.h"
#include "ProgramVector.h"
#include "heap.h"
#include "message.h"
#include "DelayProcessor.h"
#include "FractionalCircularBuffer.h"

static const size_t FD_BENCH_SIZE = 8192;
static const int FD_BENCH_BLOCKS = 512;

class FdBenchBase : public Patch {
  uint64_t sum = 0;
  int blocks = 0;
  size_t heapFree;
  bool fast;
  float phase = 0;
  float tri = 64;
  float triStep = 48;
protected:
  float delayTime;
  float nextDelay(){
    if(fast){
      tri += triStep;
      if(tri >= 3900){
        tri = 3900;
        triStep = -triStep;
      }else if(tri <= 64){
        tri = 64;
        triStep = -triStep;
      }
      return tri;
    }
    phase += 2*M_PI*0.3f*getBlockSize()/getSampleRate();
    if(phase > 2*M_PI)
      phase -= 2*M_PI;
    return 600 + 400*sinf(phase);
  }
  /** call at the end of the subclass constructor */
  void started(){
    heapFree = xPortGetFreeHeapSize();
  }
  size_t heapUsed(){
    ProgramVector* pv = getProgramVector();
    size_t total = 0;
    if(pv->checksum >= PROGRAM_VECTOR_CHECKSUM_V13 && pv->heapLocations != NULL)
      for(MemorySegment* seg = pv->heapLocations; seg->location != NULL; ++seg)
        total += seg->size;
    return total - heapFree;
  }
  virtual void run(AudioBuffer& audio) = 0;
public:
  FdBenchBase(bool fast) : fast(fast), delayTime(fast ? 64 : 600) {}
  void processAudio(AudioBuffer& audio){
    uint32_t t0 = (uint32_t)getElapsedCycles();
    run(audio);
    sum += (uint32_t)getElapsedCycles() - t0;
    if(++blocks == FD_BENCH_BLOCKS){
      debugMessage("CYC", (int)(sum / FD_BENCH_BLOCKS), (int)heapUsed());
      sum = 0;
      blocks = 0;
    }
  }
};

class FdFloatBench : public FdBenchBase {
  FastFractionalDelayProcessor* delay;
public:
  FdFloatBench(bool fast) : FdBenchBase(fast) {
    delay = FastFractionalDelayProcessor::create(FD_BENCH_SIZE);
    delay->setDelay(delayTime);
    started();
  }
  ~FdFloatBench(){
    FastFractionalDelayProcessor::destroy(delay);
  }
  void run(AudioBuffer& audio){
    FloatArray left = audio.getSamples(LEFT_CHANNEL);
    delay->smooth(left, left, nextDelay());
  }
};

class FdShortBench : public FdBenchBase {
  FractionalCircularShortBuffer* buffer;
  int16_t* in;
  int16_t* out;
public:
  FdShortBench(bool fast) : FdBenchBase(fast) {
    buffer = FractionalCircularShortBuffer::create(FD_BENCH_SIZE);
    in = new int16_t[getBlockSize()];
    out = new int16_t[getBlockSize()];
    started();
  }
  ~FdShortBench(){
    FractionalCircularShortBuffer::destroy(buffer);
    delete[] in;
    delete[] out;
  }
  void run(AudioBuffer& audio){
    FloatArray left = audio.getSamples(LEFT_CHANNEL);
    size_t len = left.getSize();
    for(size_t i=0; i<len; ++i)
      in[i] = (int16_t)(left[i]*32767);
    float next = nextDelay();
    buffer->delay(in, out, len, delayTime, next);
    delayTime = next;
    for(size_t i=0; i<len; ++i)
      left[i] = out[i]*(1/32768.0f);
  }
};

#endif // __FdBench_h__
