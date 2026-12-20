#ifndef __AwoBenchPatch_h__
#define __AwoBenchPatch_h__

#include "Patch.h"
#include "heap.h"
#include "message.h"
#include "AwoBench.h"

/**
 * Device bench patch for AwoBench: times processAudio() with the DWT cycle
 * counter (getElapsedCycles(), which the firmware resets when it wakes the
 * patch for a block) and reports, every 512 blocks, one debug message:
 *
 *   CYC <mean> <min> <max> heap <bytes> tab <address>
 *
 * cycles per block over the last 512 blocks, the heap the bench allocated
 * in its constructor, and the address of the table the first voice reads
 * at its base frequency, which tells the RAM region the tables are read
 * from.
 */
class AwoBenchPatch : public Patch {
  struct Text { // msg_itoa() returns a static buffer: copy each number out
    char buf[64];
    char* p = buf;
    Text(){ *p = '\0'; }
    void add(const char* s){
      while(*s && p < buf + sizeof(buf) - 1)
        *p++ = *s++;
      *p = '\0';
    }
  };
  static constexpr int WINDOW = 512;
  AwoBench* bench = NULL;
  int heap = 0;
  uint32_t table = 0;
  uint64_t sum = 0;
  uint32_t lo = 0xffffffff, hi = 0;
  int blocks = 0;
public:
  AwoBenchPatch(size_t tableSize, AwoBench::Mode mode){
    int before = (int)xPortGetFreeHeapSize();
    bench = new AwoBench(getSampleRate(), tableSize, mode, getBlockSize());
    heap = before - (int)xPortGetFreeHeapSize();
    table = (uint32_t)(uintptr_t)bench->getTableData();
  }
  ~AwoBenchPatch(){
    delete bench;
  }
  void processAudio(AudioBuffer& audio){
    uint32_t t0 = (uint32_t)getElapsedCycles();
    FloatArray left = audio.getSamples(LEFT_CHANNEL);
    bench->process(left);
    audio.getSamples(RIGHT_CHANNEL).copyFrom(left);
    uint32_t t = (uint32_t)getElapsedCycles() - t0;
    sum += t;
    if(t < lo) lo = t;
    if(t > hi) hi = t;
    if(++blocks == WINDOW){
      Text msg;
      msg.add("CYC "); msg.add(msg_itoa((int)(sum / WINDOW), 10));
      msg.add(" "); msg.add(msg_itoa((int)lo, 10));
      msg.add(" "); msg.add(msg_itoa((int)hi, 10));
      msg.add(" heap "); msg.add(msg_itoa(heap, 10));
      msg.add(" tab "); msg.add(msg_itoa((int)table, 16));
      debugMessage(msg.buf);
      sum = 0;
      lo = 0xffffffff;
      hi = 0;
      blocks = 0;
    }
  }
};

#endif // __AwoBenchPatch_h__
