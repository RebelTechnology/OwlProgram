#ifndef __VaBench_h__
#define __VaBench_h__

/*
 * The VoiceAllocator benchmark's voices and allocators, shared by the device
 * patches (Va*Patch.hpp) and the host benchmark (host/VoiceAllocatorBench.cpp):
 * 8 held voices of a ramp (saw) oscillator through a linear ADSR, summed by
 * VoiceAllocatorSignalGenerator (Gen) or VoiceAllocatorMultiSignalProcessor
 * (Multi, stereo, in place). The scratch buffer is the block size divided by
 * the number of chunks: 1 sums every voice in one chunk, 4 in chunks of 8 samples at a
 * block of 32.
 */
// first, so that a VoiceAllocator.h earlier on the include path is the one used
#include "VoiceAllocator.h"
#include "AbstractSynth.h"
#include "AdsrEnvelope.h"
#include "AudioBuffer.h"
#include "PolyphonicProcessor.h"
#include "RampOscillator.h"

#define VA_VOICES 8

class VaVoice : public AbstractSynth {
  RampOscillator osc;
  LinearAdsrEnvelope env;
  float gain = 0.1f;
public:
  VaVoice(float sr) : osc(sr), env(sr) {
    env.setAttack(0.01f);
    env.setDecay(0.2f);
    env.setSustain(0.6f);
    env.setRelease(0.3f);
  }
  void setFrequency(float freq){ osc.setFrequency(freq); }
  void setGain(float value){ gain = value*0.1f; }
  void gate(bool state){ env.gate(state); }
  void trigger(){ env.trigger(); }
  using AbstractSynth::process;
  float generate(){
    return osc.generate()*env.generate()*gain;
  }
  void generate(FloatArray output){
    osc.generate(output);
    env.process(output, output);
    output.multiply(gain);
  }
  /** The voice on every channel, plus an eighth of the input */
  void process(AudioBuffer& input, AudioBuffer& output){
    FloatArray left = output.getSamples(0);
    generate(left);
    for(int ch=1; ch<output.getChannels(); ++ch)
      output.getSamples(ch).copyFrom(left);
    int channels = std::min(input.getChannels(), output.getChannels());
    for(int ch=0; ch<channels; ++ch){
      float* in = input.getSamples(ch).getData();
      FloatArray out = output.getSamples(ch);
      for(size_t i=0; i<out.getSize(); ++i)
        out[i] += 0.125f*in[i];
    }
  }
};

typedef PolyphonicProcessor<VaVoice, VA_VOICES> VaAllocator;
typedef VoiceAllocatorSignalGenerator<VaAllocator, VaVoice, VA_VOICES> VaGen;
typedef VoiceAllocatorMultiSignalProcessor<VaAllocator, VaVoice, VA_VOICES> VaMulti;

template<class Allocator>
void vaHoldNotes(Allocator* allocator, float sr){
  for(int i=0; i<VA_VOICES; ++i)
    allocator->setVoice(i, new VaVoice(sr));
  for(int i=0; i<VA_VOICES; ++i)
    allocator->process(MidiMessage::note(0, 48 + 3*i, 100));
}

template<class Allocator>
void vaDestroy(Allocator* allocator){
  for(int i=0; i<VA_VOICES; ++i)
    delete allocator->getVoice(i);
  Allocator::destroy(allocator);
}

#endif // __VaBench_h__
