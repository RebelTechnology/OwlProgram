#ifndef __VaBenchPatch_h__
#define __VaBenchPatch_h__

/*
 * Device benchmark patches of the VoiceAllocator wrappers: VaGen1, VaGen4,
 * VaMulti1 and VaMulti4 (VaBench.h). Each block's cycles are read from the
 * DWT cycle counter around the wrapper's call, and every 512 blocks the
 * patch sends their mean as the debug message "CYC". The firmware reports
 * the heap used after construction.
 *
 *   make PLATFORM=OWL1 PATCHSOURCE=TestPatches/VoiceAllocatorBench PATCHNAME=VaGen4 patch
 */
#include "Patch.h"
#include "VaBench.h"

#define VA_DWT_CYCCNT ((volatile uint32_t*)0xE0001004)
#define VA_REPORT_BLOCKS 512

class VaBenchPatch : public Patch {
  uint64_t cycles = 0;
  int blocks = 0;
protected:
  void count(uint32_t start){
    cycles += *VA_DWT_CYCCNT - start;
    if(++blocks == VA_REPORT_BLOCKS){
      debugMessage("CYC", (int)(cycles/VA_REPORT_BLOCKS));
      cycles = 0;
      blocks = 0;
    }
  }
};

template<int CHUNKS>
class VaGenPatch : public VaBenchPatch {
  VaGen* gen;
public:
  VaGenPatch(){
    gen = VaGen::create(getBlockSize()/CHUNKS);
    vaHoldNotes(gen, getSampleRate());
  }
  ~VaGenPatch(){
    vaDestroy(gen);
  }
  void processAudio(AudioBuffer& buffer){
    FloatArray left = buffer.getSamples(LEFT_CHANNEL);
    uint32_t start = *VA_DWT_CYCCNT;
    gen->generate(left);
    count(start);
    buffer.getSamples(RIGHT_CHANNEL).copyFrom(left);
  }
};

template<int CHUNKS>
class VaMultiPatch : public VaBenchPatch {
  VaMulti* multi;
public:
  VaMultiPatch(){
    multi = VaMulti::create(2, getBlockSize()/CHUNKS);
    vaHoldNotes(multi, getSampleRate());
  }
  ~VaMultiPatch(){
    vaDestroy(multi);
  }
  void processAudio(AudioBuffer& buffer){
    uint32_t start = *VA_DWT_CYCCNT;
    multi->process(buffer, buffer);
    count(start);
  }
};

#endif // __VaBenchPatch_h__
