#ifndef __PolyphonicProcessor_h__
#define __PolyphonicProcessor_h__

#include <limits.h>
#include <cstdint>
#include "MidiProcessor.h"
#include "SignalGenerator.h"
#include "VoiceAllocator.h"

/**
 * Supports both Polyphonic Key Pressure and Channel Pressure Aftertouch.
 */
template<class SynthVoice, int VOICES>
class PolyphonicProcessor : public VoiceAllocator<SynthVoice, VOICES> {
  typedef VoiceAllocator<SynthVoice, VOICES> Allocator;
protected:
  static const uint8_t NO_NOTE = 0xff;
  uint8_t notes[VOICES];
  bool held[VOICES];
  // order of the last take or release of each voice
  uint32_t allocation[VOICES];
  uint32_t allocated;
  void take(uint8_t idx, MidiMessage msg){
    if(!Allocator::dosustain)
      Allocator::voice[idx]->gate(false);
    notes[idx] = msg.getNote();
    held[idx] = true;
    allocation[idx] = ++allocated;
    Allocator::voice[idx]->noteOn(msg);
  }
  void release(uint8_t idx){
    held[idx] = false;
    allocation[idx] = ++allocated;
    if(!Allocator::dosustain)
      Allocator::voice[idx]->gate(false);
  }
public:
  PolyphonicProcessor() : allocated(0) {
    for(int i=0; i<VOICES; ++i){
      notes[i] = NO_NOTE;
      held[i] = false;
      allocation[i] = 0;
    }
  }
  virtual ~PolyphonicProcessor(){};
  size_t getNumberOfTakenVoices(){
    size_t active = 0;
    for(int i=0; i<VOICES; ++i){
      if(held[i])
	active++;
    }
    return active;
  }
  /**
   * The voice already playing this note, else the voice released longest ago
   * (to let voices ring out), else the voice held longest.
   */
  uint8_t findFreeVoice(uint8_t note){
    int free_idx = -1, held_idx = 0;
    for(int i=0; i<VOICES; ++i){
      if(notes[i] == note)
	return i;
      if(held[i]){
	if(allocation[i] < allocation[held_idx] || !held[held_idx])
	  held_idx = i;
      }else if(free_idx < 0 || allocation[i] < allocation[free_idx]){
	free_idx = i;
      }
    }
    return free_idx < 0 ? held_idx : free_idx;
  }
  void noteOn(MidiMessage msg){
    take(findFreeVoice(msg.getNote()), msg);
  }
  void noteOff(MidiMessage msg){
    uint8_t note = msg.getNote();
    for(int i=0; i<VOICES; ++i)
      if(notes[i] == note && held[i])
	release(i);
  }
  void pitchbend(MidiMessage msg){
    for(int i=0; i<VOICES; ++i)
      Allocator::voice[i]->pitchbend(msg);
  }
  void modulate(MidiMessage msg){
    for(int i=0; i<VOICES; ++i)
      Allocator::voice[i]->modulate(msg);
  }
  void channelPressure(MidiMessage msg){
    // route channel pressure to all voices
    for(int i=0; i<VOICES; ++i)
      Allocator::voice[i]->setPressure(msg.getChannelPressure()/128.0f);
  }
  void polyKeyPressure(MidiMessage msg){
    // route poly key pressure to the right voice
    uint8_t note = msg.getNote();
    for(int i=0; i<VOICES; ++i)
      if(notes[i] == note)
	Allocator::voice[i]->setPressure(msg.getPolyKeyPressure()/128.0f);
  }
  void sustainOff(){
    // gate off any sustained (but not active) voices
    for(int i=0; i<VOICES; ++i){
      if(!held[i])
	Allocator::voice[i]->gate(false);
    }
  }
};

#endif /* __PolyphonicProcessor_h__ */
