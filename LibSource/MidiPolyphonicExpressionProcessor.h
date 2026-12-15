#ifndef __MidiPolyphonicExpressionProcessor_h__
#define __MidiPolyphonicExpressionProcessor_h__

#include <limits.h>
#include <cstdint>
#include "MidiProcessor.h"
#include "SignalGenerator.h"
#include "VoiceAllocator.h"

/**
 * Implementation of MPE (MIDI Polyphonic Expression) message processing.
 * We are controlling an AbstractSynth with:
 * X: Pitch Bend: setFrequency()
 * Y: CC74 or CC1 : setModulation()
 * Z: Channel Pressure : setPressure()
 *
 * One zone: the Lower Zone (Master Channel 1, Member Channels from 2 upwards)
 * or the Upper Zone (Master Channel 16, Member Channels from 15 downwards),
 * selected by an MPE Configuration Message. Any channel other than the Master
 * Channel is taken as a Member Channel.
 * A note on a Member Channel takes a free voice, and that channel's pitch bend,
 * CC74 and pressure go to that voice until the channel or the voice starts
 * another note, so they also shape the release.
 */
template<class SynthVoice, int VOICES>
class MidiPolyphonicExpressionProcessor : public VoiceAllocator<SynthVoice, VOICES> {
  typedef VoiceAllocator<SynthVoice, VOICES> Allocator;
protected:
  static const uint8_t NO_NOTE = 0xff;
  static const uint8_t NO_CHANNEL = 0xff;
  static const uint8_t NO_VOICE = 0xff;
  static const uint8_t CHANNELS = 16;
  uint8_t notes[VOICES];
  bool held[VOICES];
  // order of the last take or release of each voice
  uint32_t allocation[VOICES];
  uint32_t allocated = 0;
  // Member Channel (0-based) of each voice's note, NO_CHANNEL for Master Channel notes
  uint8_t voice_channel[VOICES];
  uint8_t channel_voice[CHANNELS];
  // Note level pitch bend (semitones), modulation and pressure of each channel
  float note_pitchbend[CHANNELS];
  float note_modulation[CHANNELS];
  float note_pressure[CHANNELS];
  // One channel (usually Channel 1) is used for global messages
  // The global channel is set by the "MPE Zone." When the MPE Zone is the Lower Zone, Channel 1 is used for global messages. When the MPE Zone is Upper Zone is, Channel 16 is used for global messages.
  uint8_t master_channel = 1;
  float zone_pitchbend = 0;
  float zone_pressure = 0;
  float zone_modulation = 0;
  float note_pitchbend_range = 48;

  float getNotePitchBend(uint8_t idx){
    return voice_channel[idx] == NO_CHANNEL ? 0 : note_pitchbend[voice_channel[idx]];
  }
  float getNoteModulation(uint8_t idx){
    return voice_channel[idx] == NO_CHANNEL ? 0 : note_modulation[voice_channel[idx]];
  }
  float getNotePressure(uint8_t idx){
    return voice_channel[idx] == NO_CHANNEL ? 0 : note_pressure[voice_channel[idx]];
  }
  void take(uint8_t idx, uint8_t ch, MidiMessage msg){
    if(!Allocator::dosustain)
      Allocator::voice[idx]->gate(false);
    uint8_t previous = voice_channel[idx];
    if(previous != NO_CHANNEL && channel_voice[previous] == idx)
      channel_voice[previous] = NO_VOICE;
    if(ch != NO_CHANNEL)
      channel_voice[ch] = idx;
    voice_channel[idx] = ch;
    notes[idx] = msg.getNote();
    held[idx] = true;
    allocation[idx] = ++allocated;
    SynthVoice* v = Allocator::voice[idx];
    v->setPitchBend(zone_pitchbend + getNotePitchBend(idx));
    v->setModulation(zone_modulation + getNoteModulation(idx));
    v->setPressure(zone_pressure + getNotePressure(idx));
    v->noteOn(msg);
  }
  void release(uint8_t idx){
    held[idx] = false;
    allocation[idx] = ++allocated;
    if(!Allocator::dosustain)
      Allocator::voice[idx]->gate(false);
  }
  uint8_t getMemberVoice(MidiMessage msg){
    return channel_voice[msg.getChannel()];
  }
public:
  MidiPolyphonicExpressionProcessor() {
    for(int i=0; i<VOICES; ++i){
      notes[i] = NO_NOTE;
      held[i] = false;
      allocation[i] = 0;
      voice_channel[i] = NO_CHANNEL;
    }
    for(int i=0; i<CHANNELS; ++i){
      channel_voice[i] = NO_VOICE;
      note_pitchbend[i] = 0;
      note_modulation[i] = 0;
      note_pressure[i] = 0;
    }
  }
  virtual ~MidiPolyphonicExpressionProcessor(){};

  /**
   * The voice released longest ago (to let voices ring out), else the voice
   * held longest. For a Master Channel note, the voice already playing it.
   */
  uint8_t findFreeVoice(MidiMessage msg){
    bool zone = isMasterChannel(msg);
    uint8_t note = msg.getNote();
    int free_idx = -1, held_idx = 0;
    for(int i=0; i<VOICES; ++i){
      if(zone && notes[i] == note && voice_channel[i] == NO_CHANNEL)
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

  void releaseVoicesForNote(MidiMessage msg){
    uint8_t note = msg.getNote();
    for(int i=0; i<VOICES; ++i)
      if(notes[i] == note && held[i] && voice_channel[i] == NO_CHANNEL)
	release(i);
  }

  void noteOn(MidiMessage msg){
    uint8_t idx = findFreeVoice(msg);
    take(idx, isMasterChannel(msg) ? NO_CHANNEL : msg.getChannel(), msg);
  }

  void noteOff(MidiMessage msg){
    if(isMasterChannel(msg)){ // Zone message
      releaseVoicesForNote(msg);
    }else{
      // a sender may start a second note on a channel before ending the first
      uint8_t ch = msg.getChannel();
      uint8_t note = msg.getNote();
      for(int i=0; i<VOICES; ++i)
	if(notes[i] == note && held[i] && voice_channel[i] == ch)
	  release(i);
    }
  }
  void controlChange(MidiMessage msg){
    switch(msg.getControllerNumber()){
    case MIDI_CC_MODULATION: // handle modulation same as CC74 for non-MPE compatibility
    case MIDI_CC_FREQ_CUTOFF: {
      // All MPE receivers are required to respond to CC #74 at the Zone and Note level. If a device receives CC #74
      // on both a Master Channel and Member Channel, it must combine such data meaningfully and separately for
      // each sounding note.
      float value = Allocator::mod_range * msg.getControllerValue();
      if(isMasterChannel(msg)){ // Zone message
	zone_modulation = value;
	for(int i=0; i<VOICES; ++i)
	  Allocator::voice[i]->setModulation(value + getNoteModulation(i));
      }else{
	note_modulation[msg.getChannel()] = value;
	uint8_t idx = getMemberVoice(msg);
	if(idx != NO_VOICE)
	  Allocator::voice[idx]->setModulation(zone_modulation + value);
      }
      break;
    }
    default:
      Allocator::controlChange(msg);
      break;
    }
  }
  void rpn(uint16_t id, uint8_t msb, uint8_t lsb, MidiMessage msg){
    switch(id){
    case MIDI_RPN_PITCH_BEND_RANGE: {
      float semitones = msb + lsb/100.0f; // semitones and cents
      if(isMasterChannel(msg)){
	Allocator::setPitchBendRange(semitones);
      }else{
	note_pitchbend_range = semitones;
      }
      break;
    }
    case MIDI_RPN_MPE_CONFIGURATION: {
      uint8_t n = msg.getChannel();
      uint8_t mm = msb;
      // mm=0: MPE is Off (No Channels)
      // mm=1 to F: Assigns that number of MIDI Channels to the Zone
      if(mm != 0){
	if(n == 0x0) // n=0: Lower Zone Master Channel
	  master_channel = 1;
	else if(n == 0xf) // n=F: Upper Zone Master Channel
	  master_channel = 16;
	else
	  break; // All other channel values are invalid and should be ignored
	// A configured zone starts with the default bend ranges: 2 semitones
	// on the Master Channel and 48 on the Member Channels
	Allocator::setPitchBendRange(2);
	note_pitchbend_range = 48;
      }
      // Each Zone is activated with its own message, which can be sent in either order.
      // Sending an MCM with the number of Member Channels set to zero deactivates that Zone.
      break;
    }
    default:
      Allocator::rpn(id, msb, lsb, msg);
      break;
    }
  }
  bool isMasterChannel(MidiMessage msg){
    return msg.getChannel()+1 == master_channel;
  }
  uint8_t getMasterChannel(){
    return master_channel;
  }
  float getNotePitchBendRange(){
    return note_pitchbend_range;
  }
  void pitchbend(MidiMessage msg){
    // Pitch Bend is both a Zone Message and a Note Level Message. If an MPE synthesizer receives Pitch Bend (for example) on both a Master and a Member Channel, it must combine the data meaningfully. The same is true for Channel Pressure.
    if(isMasterChannel(msg)){ // Zone message
      // the voices' range is already per bend step
      zone_pitchbend = Allocator::getPitchBendRange()*msg.getPitchBend();
      for(int i=0; i<VOICES; ++i)
	Allocator::voice[i]->setPitchBend(zone_pitchbend + getNotePitchBend(i));
    }else{
      float value = note_pitchbend_range*msg.getPitchBend()/8192.0f;
      note_pitchbend[msg.getChannel()] = value;
      uint8_t idx = getMemberVoice(msg);
      if(idx != NO_VOICE) // Note level message
	Allocator::voice[idx]->setPitchBend(zone_pitchbend + value);
    }
  }
  void channelPressure(MidiMessage msg){
    // All MPE receivers are required to respond to Channel Pressure at the Note and Zone level.
    // If a device receives Channel Pressure on both a Master Channel and Member Channel it must
    // combine such data meaningfully and separately for each sounding note.
    float value = msg.getChannelPressure()/128.0f;
    if(isMasterChannel(msg)){ // Zone message
      zone_pressure = value;
      for(int i=0; i<VOICES; ++i)
	Allocator::voice[i]->setPressure(value + getNotePressure(i));
    }else{
      note_pressure[msg.getChannel()] = value;
      uint8_t idx = getMemberVoice(msg);
      if(idx != NO_VOICE) // Note level message
	Allocator::voice[idx]->setPressure(zone_pressure + value);
    }
  }
  void polyKeyPressure(MidiMessage msg){
    // Polyphonic Key Pressure may be used with notes on the Master Channel, but not on other Channels
    if(isMasterChannel(msg)){
      uint8_t note = msg.getNote();
      for(int i=0; i<VOICES; ++i)
	if(Allocator::voice[i]->getNote() == note)
	  Allocator::voice[i]->setPressure(msg.getPolyKeyPressure()/128.0f);
    }
  }
  void sustainOff(){
    // gate off any sustained (but not active) voices
    for(int i=0; i<VOICES; ++i){
      if(!held[i])
	Allocator::voice[i]->gate(false);
    }
  }
};

#endif /* __MidiPolyphonicExpressionProcessor_h__ */
