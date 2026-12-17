#ifndef __VoiceFramework_h__
#define __VoiceFramework_h__

#include <cmath>
#include <cstdint>
#include <cstring>
#include "FloatArray.h"
#include "Resource.h"
#include "OpenWareMidiControl.h"
#include "AbstractSynth.h"
#include "VelocityCurve.h"
#include "MidiPolyphonicExpressionProcessor.h"
#include "ParamResponse.h"

/**
 * VoiceFramework: the MIDI and MPE voice layer of a synth patch. It routes
 * notes and expression to VOICES voices and renders them, adding to each:
 *
 * - per-note pitch bend, pressure and slide (CC74), from the MPE Member
 *   Channels (MidiPolyphonicExpressionProcessor: a Member Channel note takes
 *   a free voice and its channel's expression follows it into the release),
 *   combined with the Zone's (Master Channel) values, and smoothed per block
 *   with one time constant (setSmoothingTime(), default 5 ms);
 * - glide (setGlide(): off, always, or only between overlapping notes), an
 *   exponential portamento of the key, time constant setGlideTime(); CC65
 *   switches it on and off and CC5 sets its time, on the Master Channel;
 * - three play modes: VOICE_POLY, VOICE_MONO (last-note priority, each note
 *   retriggers) and VOICE_LEGATO (an overlapping note changes pitch without
 *   retriggering);
 * - voice stealing with a short fade: a note given a voice that is still
 *   sounding (held, or released less than setRingTime() ago) fades the old
 *   note out over setFadeTime() (default 3 ms, raised cosine) and then starts,
 *   so the new note is late by the fade, rounded up to whole blocks. A note
 *   sounds at least the fade time before its fade begins, and notes given
 *   to a voice while it fades replace the one waiting without restarting
 *   the fade: under steals faster than the fade (a storm of retriggers on
 *   few voices) the newest note still sounds, late by up to twice the fade;
 * - a runtime voice limit (setVoiceLimit()): notes are given to, and steal
 *   from, the first n voices only; voices past n that sound when n drops
 *   fade out with the steal fade, and are free again when it rises;
 * - velocity curves (VelocityMap);
 * - an omni mode (setMpe(false)) that takes every channel as the Master
 *   Channel, for a keyboard that isn't MPE;
 * - settings saved in a patch's .cfg resource (applySetting(), loadVoiceCfg()).
 *
 * A Member Channel's pressure and slide go back to 0 and setSlideDefault()
 * (64/127, the MPE recommended initial timbre) at its note-off, so a note
 * that is sent without initial values starts the same as one that is; the
 * released note keeps its own.
 *
 * Voice is the caller's DSP voice. Per block, before generate(), it gets:
 *   void setFrequency(float hz);     // key, glide and bend
 *   void setPressure(float p);       // 0..1
 *   void setModulation(float s);     // slide, 0..1
 * and at note events:
 *   void setGain(float g);           // the velocity curve's gain, at note-on
 *   void gate(bool on);              // note-on, note-off
 *   void trigger();                  // a mono note retriggers the envelope
 *   void reset();                    // silence at once, before a new note
 *   void generate(FloatArray out);   // write (not add) a block
 * or, for the stereo generate(left, right),
 *   void generate(FloatArray left, FloatArray right);
 * A voice released more than setRingTime() ago (default 1 s, set it to at
 * least the voice's release) is not rendered.
 *
 * Memory: create() allocates the object and one block buffer per channel;
 * nothing is allocated while processing. The voices are the caller's
 * (setVoice()).
 */

enum VoiceMode { VOICE_POLY, VOICE_MONO, VOICE_LEGATO };
enum GlideMode { GLIDE_OFF, GLIDE_ALWAYS, GLIDE_LEGATO };
enum VelocityCurveType {
  VELOCITY_DLS,    // gain = (m v + b)^2, the DLS concave curve (VelocityCurve)
  VELOCITY_DB,     // linear in dB: v 1 at -range dB, 127 at 0 dB
  VELOCITY_LINEAR, // linear in amplitude, from 10^(-range/20) at v 1 to 1 at 127
  VELOCITY_FIXED   // 1 whatever the velocity
};

/**
 * A MIDI velocity (1..127, fractional for 14-bit velocity) to a gain in
 * (0, 1], by one of VelocityCurveType's curves over a dynamic range in dB
 * (default 72): velocity 1 is -range dB and 127 is 0 dB on every curve but
 * VELOCITY_FIXED.
 */
class VelocityMap {
  VelocityCurveType curve = VELOCITY_DLS;
  float range = 72;
  float floor = 0.000251189f; // 10^(-72/20)
  VelocityCurve dls;
public:
  void setCurve(VelocityCurveType c){
    curve = c;
  }
  VelocityCurveType getCurve() const {
    return curve;
  }
  void setDynamicRange(float db){
    range = db;
    floor = exp10f(-db/20);
    dls.setDynamicRange(db);
  }
  float getDynamicRange() const {
    return range;
  }
  float gain(float velocity){
    float v = velocity < 1 ? 1 : (velocity > 127 ? 127 : velocity);
    switch(curve){
    case VELOCITY_DB:
      return exp10f(-range*(127 - v)/(126*20));
    case VELOCITY_LINEAR:
      return floor + (1 - floor)*(v - 1)/126;
    case VELOCITY_FIXED:
      return 1;
    case VELOCITY_DLS:
    default:
      return dls.velocityToGain(v);
    }
  }
};

/**
 * A patch's saved settings: a resource, by the Witch's convention named
 * `<patch name>.cfg`, of 4-byte records in the framing of the Witch's
 * BusMessages (owl-fx-kb 16), applied in file order. Byte 0 says what a
 * record is:
 *
 * - VOICE_CFG_PARAMETER (0xb0, OWL_COMMAND_PARAMETER): byte 1 a
 *   PatchParameterId, bytes 2-3 the value x 8192 as an int16, high byte
 *   first (the Witch's parameter record);
 * - a USB-MIDI packet header, cable 0 (0x0b for a CC: the Witch's CC
 *   record): bytes 1-3 a MIDI message;
 * - VOICE_CFG_SETTING: byte 1 a VoiceSetting, bytes 2-3 a uint16, high byte
 *   first, in that setting's unit;
 * - VOICE_CFG_DEPTH, VOICE_CFG_SNAPSHOT, VOICE_CFG_MACRO: VoiceMacros'
 *   macro depths, snapshots, and macro and morph positions, the value x 8192
 *   as an int16 like a parameter's.
 *
 * The VoiceFramework tags have a zero low nibble, a USB-MIDI code index that
 * is reserved, and a high nibble the OWL protocol doesn't use (0xa0-0xf0),
 * so no record of one kind reads as another. Unknown records are skipped,
 * and a trailing part record is ignored.
 */
enum VoiceCfgTag {
  VOICE_CFG_PARAMETER = 0xb0,
  VOICE_CFG_SETTING = 0x50,
  VOICE_CFG_DEPTH = 0x60,    // byte 1: macro << 5 | parameter index
  VOICE_CFG_SNAPSHOT = 0x70, // byte 1: snapshot << 7 | parameter index
  VOICE_CFG_MACRO = 0x80     // byte 1: macro, or VOICE_CFG_MORPH
};
static const uint8_t VOICE_CFG_MORPH = 0xff;

/** VoiceFramework settings, as VOICE_CFG_SETTING records; the values are file format */
enum VoiceSetting {
  VOICE_SET_MODE = 1,            // VoiceMode
  VOICE_SET_GLIDE = 2,           // GlideMode
  VOICE_SET_GLIDE_TIME = 3,      // ms
  VOICE_SET_PORTAMENTO = 4,      // 0 off, 1 on (as CC65)
  VOICE_SET_VELOCITY_CURVE = 5,  // VelocityCurveType
  VOICE_SET_VELOCITY_RANGE = 6,  // dynamic range, 0.01 dB
  VOICE_SET_ZONE_BEND_RANGE = 7, // Master Channel bend range, cents
  VOICE_SET_NOTE_BEND_RANGE = 8, // Member Channel bend range, cents
  VOICE_SET_MPE = 9,             // 1 MPE, 0 omni
  VOICE_SET_FADE_TIME = 10,      // steal fade, 10 us
  VOICE_SET_RING_TIME = 11,      // ms
  VOICE_SET_SMOOTHING_TIME = 12, // bend, pressure and slide, 10 us
  VOICE_SET_SLIDE_DEFAULT = 13   // 0..127
};

struct VoiceCfgRecord {
  uint8_t data[4];
  static VoiceCfgRecord make(uint8_t tag, uint8_t id, uint16_t word){
    VoiceCfgRecord r;
    r.data[0] = tag;
    r.data[1] = id;
    r.data[2] = word >> 8;
    r.data[3] = word & 0xff;
    return r;
  }
  static uint16_t fixed(float x){
    float v = roundf(x*8192);
    return (uint16_t)(int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
  }
  static VoiceCfgRecord setting(VoiceSetting id, uint16_t value){
    return make(VOICE_CFG_SETTING, id, value);
  }
  static VoiceCfgRecord parameter(uint8_t pid, float value){
    return make(VOICE_CFG_PARAMETER, pid, fixed(value));
  }
  static VoiceCfgRecord midi(MidiMessage msg){
    VoiceCfgRecord r;
    for(int i=0; i<4; ++i)
      r.data[i] = msg.data[i];
    r.data[0] &= 0x0f; // cable 0
    return r;
  }
  static VoiceCfgRecord depth(int macro, int index, float d){
    return make(VOICE_CFG_DEPTH, (macro << 5) | (index & 0x1f), fixed(d));
  }
  static VoiceCfgRecord snapshot(int slot, int index, float x){
    return make(VOICE_CFG_SNAPSHOT, ((slot & 1) << 7) | (index & 0x7f), fixed(x));
  }
  static VoiceCfgRecord macro(int m, float x){
    return make(VOICE_CFG_MACRO, m, fixed(x));
  }
  static VoiceCfgRecord morph(float x){
    return make(VOICE_CFG_MACRO, VOICE_CFG_MORPH, fixed(x));
  }
  uint8_t getTag() const {
    return data[0];
  }
  uint8_t getId() const {
    return data[1];
  }
  uint16_t getWord() const {
    return (data[2] << 8) | data[3];
  }
  float getFixed() const {
    return (int16_t)getWord()/8192.0f;
  }
  bool isParameter() const {
    return data[0] == VOICE_CFG_PARAMETER;
  }
  bool isMidi() const {
    return (data[0] & 0xf0) == 0 && (data[0] & 0x0f) >= USB_COMMAND_2BYTE_SYSTEM_COMMON;
  }
  MidiMessage getMidiMessage() const {
    return MidiMessage(data[0], data[1], data[2], data[3]);
  }
};

/**
 * Apply a .cfg image's records in order with target.applyRecord(record):
 * typically a patch's own, which offers each record to its VoiceFramework
 * and VoiceMacros (applyRecord(), true when taken), sets a parameter
 * record's parameter, and processes a MIDI record as received MIDI.
 * Returns the number of records.
 */
template<class Target>
size_t applyVoiceCfg(Target& target, const void* data, size_t bytes){
  const uint8_t* p = (const uint8_t*)data;
  size_t n = bytes/sizeof(VoiceCfgRecord);
  for(size_t i=0; i<n; ++i){
    VoiceCfgRecord r;
    memcpy(r.data, p + 4*i, 4); // a resource need not be word aligned
    target.applyRecord(r);
  }
  return n;
}

/**
 * Load the resource name (e.g. "MyPatch.cfg") and apply it, as
 * applyVoiceCfg(): from a patch's constructor, as the Witch's restore().
 * A missing resource applies nothing. Returns the number of records.
 */
template<class Target>
size_t loadVoiceCfg(Target& target, const char* name){
  Resource* resource = Resource::load(name);
  if(resource == NULL)
    return 0;
  size_t n = resource->hasData() ? applyVoiceCfg(target, resource->getData(), resource->getSize()) : 0;
  Resource::destroy(resource);
  return n;
}

/**
 * One voice's MIDI-side state: what MidiPolyphonicExpressionProcessor sets
 * (note, velocity, gate, bend in semitones, pressure, slide) and what
 * VoiceFramework renders from it.
 */
template<class Voice>
class VoiceSlot : public AbstractSynth {
public:
  enum State { IDLE, ACTIVE, FADING };
  Voice* voice = NULL;
  uint8_t velocity = 0;
  bool held = false;
  float pressure = 0;
  float slide = 0;
  State state = IDLE;
  // rendered: the key (gliding), bend, pressure and slide now
  float key = 60;
  float bendNow = 0;
  float pressureNow = 0;
  float slideNow = 0;
  float glideFrom = 60;
  uint32_t age = 0; // samples since the gate went off
  size_t fadePos = 0;
  size_t fadeDelay = 0; // samples the old note sounds on before its fade
  size_t sounded = 0;   // samples rendered since the note began, up to the fade length
  bool gateHeld = false; // a steal's note-off waits for the fade, which closes the gate
  bool retiring = false; // past the voice limit: the fade ends in silence, not a new note

  // AbstractSynth's frequency and gain are rendered per block, not here
  void setFrequency(float){}
  void setGain(float){}
  void trigger(){}
  void setNote(uint8_t n){
    note = n;
  }
  void setPitchBend(float semitones){
    pb = semitones;
  }
  void setModulation(float value){
    slide = value;
  }
  void setPressure(float value){
    pressure = value;
  }
  void gate(bool on){
    if(on)
      return; // notes start through noteOn() only
    if(held)
      age = 0;
    held = false;
    if(state == ACTIVE && !gateHeld)
      voice->gate(false);
  }
  void noteOn(MidiMessage msg){
    note = msg.getNote();
    velocity = msg.getVelocity();
    held = true;
  }
  void noteOff(MidiMessage){
    gate(false);
  }
};

template<class Voice, int VOICES>
class VoiceFramework : public MidiPolyphonicExpressionProcessor<VoiceSlot<Voice>, VOICES> {
public:
  typedef VoiceSlot<Voice> Slot;
  typedef MidiPolyphonicExpressionProcessor<Slot, VOICES> Mpe;
  typedef VoiceAllocator<Slot, VOICES> Allocator;
  static const uint8_t MIDI_CC_PORTAMENTO_TIME = 5;
protected:
  static const int STACK = 16;
  Slot slots[VOICES];
  FloatArray buffer;
  FloatArray bufferRight;
  float sr;
  VelocityMap velocityMap;
  VoiceMode mode = VOICE_POLY;
  GlideMode glideMode = GLIDE_OFF;
  bool portamento = true;
  bool mpe = true;
  float glideTime = 0.05f;
  float smoothTime = 0.005f;
  float slideDefault = 64/127.0f;
  size_t fadeLength;
  uint32_t ringSamples;
  float lastKey = -1;
  // per-block coefficients, for the block size last rendered
  size_t coeffBlock = 0;
  float glideCoeff = 0;
  float smoothCoeff = 0;
  // mono note stack, oldest first
  uint8_t stackNote[STACK];
  uint8_t stackChannel[STACK];
  int stackSize = 0;
  int voiceLimit = VOICES;

  bool audible(const Slot& s) const {
    return s.state != Slot::IDLE && (s.held || s.age < ringSamples);
  }
  bool anyHeld() const {
    for(int i=0; i<VOICES; ++i)
      if(slots[i].held)
	return true;
    return false;
  }
  bool glides(bool legato) const {
    return portamento && lastKey >= 0 && glideTime > 0 &&
      (glideMode == GLIDE_ALWAYS || (glideMode == GLIDE_LEGATO && legato));
  }
  static float clamp01(float x){
    return x < 0 ? 0 : (x > 1 ? 1 : x);
  }
  void applyControls(Slot& s){
    s.voice->setFrequency(s.getTuning()*exp2f((s.key + s.bendNow - 69)*(1/12.0f)));
    s.voice->setPressure(clamp01(s.pressureNow));
    s.voice->setModulation(clamp01(s.slideNow));
  }
  /** Start the slot's note now: controls at their targets, the key at glideFrom */
  void begin(Slot& s){
    if(s.retiring){
      // the fade of a voice past the limit ends in silence
      s.retiring = false;
      s.state = Slot::IDLE;
      s.voice->gate(false);
      return;
    }
    s.state = Slot::ACTIVE;
    s.sounded = 0;
    s.gateHeld = false;
    s.key = s.glideFrom;
    s.bendNow = s.getPitchBend();
    s.pressureNow = s.pressure;
    s.slideNow = s.slide;
    s.voice->reset();
    s.voice->setGain(velocityMap.gain(s.velocity));
    applyControls(s);
    s.voice->gate(true);
    if(!s.held){
      s.voice->gate(false);
      s.age = 0;
    }
  }
  /** A note was given to slot idx (by the allocator or the mono stack) */
  void start(int idx, bool wasAudible, bool legato){
    Slot& s = slots[idx];
    s.glideFrom = glides(legato) ? lastKey : s.getNote();
    lastKey = s.getNote();
    if(s.state == Slot::FADING){
      s.retiring = false;
      return; // the fade in progress starts the latest note
    }
    if(wasAudible){
      s.fadeDelay = s.state == Slot::ACTIVE && s.sounded < fadeLength ? fadeLength - s.sounded : 0;
      s.state = Slot::FADING;
      s.fadePos = 0;
    }else{
      begin(s);
    }
  }
  /** findFreeVoice(), within the first voiceLimit voices */
  uint8_t findVoice(MidiMessage msg){
    if(voiceLimit == VOICES)
      return this->findFreeVoice(msg);
    bool zone = this->isMasterChannel(msg);
    uint8_t note = msg.getNote();
    int free_idx = -1, held_idx = 0;
    for(int i=0; i<voiceLimit; ++i){
      if(zone && this->notes[i] == note && this->voice_channel[i] == Mpe::NO_CHANNEL)
	return i;
      if(this->held[i]){
	if(this->allocation[i] < this->allocation[held_idx] || !this->held[held_idx])
	  held_idx = i;
      }else if(free_idx < 0 || this->allocation[i] < this->allocation[free_idx]){
	free_idx = i;
      }
    }
    return free_idx < 0 ? held_idx : free_idx;
  }
  /** Voice idx is past the limit: drop its note from the allocator and fade it out */
  void retire(int idx){
    uint8_t ch = this->voice_channel[idx];
    if(ch != Mpe::NO_CHANNEL && this->channel_voice[ch] == idx)
      this->channel_voice[ch] = Mpe::NO_VOICE;
    this->voice_channel[idx] = Mpe::NO_CHANNEL;
    this->notes[idx] = Mpe::NO_NOTE;
    this->held[idx] = false;
    Slot& s = slots[idx];
    s.held = false;
    if(s.state == Slot::IDLE)
      return;
    s.retiring = true;
    if(s.state == Slot::ACTIVE){
      s.fadeDelay = s.sounded < fadeLength ? fadeLength - s.sounded : 0;
      s.state = Slot::FADING;
      s.fadePos = 0;
    }
  }
  void resetChannel(uint8_t ch){
    this->note_pressure[ch] = 0;
    this->note_modulation[ch] = slideDefault;
  }
  /** Give voice 0 to a note, routing its channel's expression to it, as take() */
  void assignMono(uint8_t ch, uint8_t note, uint8_t velocity){
    uint8_t previous = this->voice_channel[0];
    if(previous != Mpe::NO_CHANNEL && this->channel_voice[previous] == 0)
      this->channel_voice[previous] = Mpe::NO_VOICE;
    if(ch != Mpe::NO_CHANNEL)
      this->channel_voice[ch] = 0;
    this->voice_channel[0] = ch;
    this->notes[0] = note;
    this->held[0] = true;
    this->allocation[0] = ++this->allocated;
    Slot& s = slots[0];
    s.setNote(note);
    s.velocity = velocity;
    s.held = true;
    s.setPitchBend(this->zone_pitchbend + this->getNotePitchBend(0));
    s.setModulation(this->zone_modulation + this->getNoteModulation(0));
    s.setPressure(this->zone_pressure + this->getNotePressure(0));
  }
  void monoPlay(uint8_t ch, uint8_t note, uint8_t velocity, bool retrigger){
    Slot& s = slots[0];
    bool sounding = s.state == Slot::ACTIVE && s.held;
    bool wasAudible = audible(s);
    assignMono(ch, note, velocity);
    if(sounding && (!retrigger || mode == VOICE_LEGATO)){
      // legato: the key glides or jumps, the envelope carries on
      if(!glides(true))
	s.key = note;
      lastKey = note;
    }else if(sounding || (wasAudible && s.state == Slot::ACTIVE)){
      // retrigger from the envelope's current level: no fade needed
      if(!glides(false))
	s.key = note;
      lastKey = note;
      s.bendNow = s.getPitchBend();
      s.voice->setGain(velocityMap.gain(velocity));
      s.voice->trigger();
      s.voice->gate(true);
    }else{
      start(0, wasAudible, false);
    }
  }
  void monoNoteOn(MidiMessage msg){
    uint8_t ch = this->isMasterChannel(msg) ? Mpe::NO_CHANNEL : msg.getChannel();
    uint8_t note = msg.getNote();
    removeFromStack(note, ch);
    if(stackSize == STACK)
      removeAt(0);
    stackNote[stackSize] = note;
    stackChannel[stackSize] = ch;
    stackSize++;
    monoPlay(ch, note, msg.getVelocity(), true);
  }
  void monoNoteOff(MidiMessage msg){
    uint8_t ch = this->isMasterChannel(msg) ? Mpe::NO_CHANNEL : msg.getChannel();
    uint8_t note = msg.getNote();
    bool top = stackSize > 0 && stackNote[stackSize-1] == note && stackChannel[stackSize-1] == ch;
    if(!removeFromStack(note, ch) || !top)
      return;
    if(stackSize > 0){
      // back to the previous held note, at the velocity sounding
      monoPlay(stackChannel[stackSize-1], stackNote[stackSize-1], slots[0].velocity,
	       mode == VOICE_MONO);
    }else{
      this->held[0] = false;
      this->allocation[0] = ++this->allocated;
      if(!this->dosustain)
	slots[0].gate(false);
    }
  }
  bool removeFromStack(uint8_t note, uint8_t ch){
    for(int i=0; i<stackSize; ++i){
      if(stackNote[i] == note && stackChannel[i] == ch){
	removeAt(i);
	return true;
      }
    }
    return false;
  }
  void removeAt(int i){
    for(int j=i; j<stackSize-1; ++j){
      stackNote[j] = stackNote[j+1];
      stackChannel[j] = stackChannel[j+1];
    }
    stackSize--;
  }
  void updateCoefficients(size_t len){
    if(len == coeffBlock)
      return;
    coeffBlock = len;
    setGlideTime(glideTime);
    setSmoothingTime(smoothTime);
  }
  static float blockCoeff(float seconds, float sr, size_t len){
    return seconds > 0 ? expf(-(float)len/(seconds*sr)) : 0;
  }
  /** one block of one-pole smoothing towards x, landing on it when close */
  static void approach(float& y, float x, float k, float eps){
    y = x + (y - x)*k;
    if(fabsf(y - x) < eps)
      y = x;
  }
  // render()'s output: a voice's block in buf (and bufR), summed into out
  struct MonoMix {
    FloatArray out, buf;
    void clear(){ out.clear(); }
    void generate(Voice* v){ v->generate(buf); }
    void scale(size_t k, float g){ buf[k] *= g; }
    void add(){ out.add(buf); }
  };
  struct StereoMix {
    FloatArray left, right, bufL, bufR;
    void clear(){ left.clear(); right.clear(); }
    void generate(Voice* v){ v->generate(bufL, bufR); }
    void scale(size_t k, float g){ bufL[k] *= g; bufR[k] *= g; }
    void add(){ left.add(bufL); right.add(bufR); }
  };
  /** The one per-voice loop, for both generate()s: controls, steal fade, ring time */
  template<class Mix>
  void render(Mix& mix, size_t len){
    updateCoefficients(len);
    mix.clear();
    for(int i=0; i<VOICES; ++i){
      Slot& s = slots[i];
      if(s.state == Slot::IDLE)
	continue;
      if(s.state == Slot::FADING){
	// the old note's controls stay as they were
	if(s.gateHeld && s.fadePos + len > s.fadeDelay){
	  s.voice->gate(false);
	  s.gateHeld = false;
	}
	mix.generate(s.voice);
	for(size_t k=0; k<len; ++k){
	  size_t p = s.fadePos + k;
	  if(p >= s.fadeDelay){
	    p -= s.fadeDelay;
	    mix.scale(k, p < fadeLength ? 0.5f + 0.5f*cosf((float)M_PI*p/fadeLength) : 0);
	  }
	}
	mix.add();
	s.fadePos += len;
	if(s.fadePos >= s.fadeDelay + fadeLength)
	  begin(s);
	continue;
      }
      approach(s.key, s.getNote(), glideCoeff, 1e-4f);
      approach(s.bendNow, s.getPitchBend(), smoothCoeff, 1e-5f);
      approach(s.pressureNow, s.pressure, smoothCoeff, 1e-6f);
      approach(s.slideNow, s.slide, smoothCoeff, 1e-6f);
      applyControls(s);
      mix.generate(s.voice);
      mix.add();
      if(s.sounded < fadeLength)
	s.sounded += len;
      if(!s.held){
	s.age += len;
	if(s.age >= ringSamples)
	  s.state = Slot::IDLE;
      }
    }
  }
public:
  /** bufferRight, for the stereo generate(), may be empty if it is not used */
  VoiceFramework(float sr, FloatArray buffer, FloatArray bufferRight = FloatArray())
    : buffer(buffer), bufferRight(bufferRight), sr(sr) {
    for(int i=0; i<VOICES; ++i)
      Allocator::voice[i] = &slots[i];
    Allocator::mod_range = 1/127.0f; // slide 0..1
    for(int ch=0; ch<Mpe::CHANNELS; ++ch)
      resetChannel(ch);
    setFadeTime(0.003f);
    setRingTime(1.0f);
  }
  virtual ~VoiceFramework(){}

  void setVoice(size_t index, Voice* v){
    if(index < VOICES)
      slots[index].voice = v;
  }
  Voice* getVoice(size_t index){
    return index < VOICES ? slots[index].voice : NULL;
  }
  const Slot& getSlot(size_t index) const {
    return slots[index < VOICES ? index : 0];
  }
  /** True while the voice renders: held, fading, or within its ring time */
  bool isActive(size_t index) const {
    return index < VOICES && slots[index].state != Slot::IDLE;
  }
  VelocityMap& getVelocityMap(){
    return velocityMap;
  }
  /**
   * Polyphony, 1..VOICES (clamped; default VOICES): notes take and steal
   * only the first n voices. Voices past n that are sounding when n drops
   * fade out over the fade time; cheap to call every block.
   */
  void setVoiceLimit(int n){
    n = n < 1 ? 1 : (n > VOICES ? VOICES : n);
    for(int i=n; i<voiceLimit; ++i)
      retire(i);
    voiceLimit = n;
  }
  int getVoiceLimit() const {
    return voiceLimit;
  }
  void setVelocityCurve(VelocityCurveType c){
    velocityMap.setCurve(c);
  }
  void setDynamicRange(float db){
    velocityMap.setDynamicRange(db);
  }
  void setMode(VoiceMode m){
    if(m != mode){
      allNotesOff();
      mode = m;
    }
  }
  VoiceMode getMode() const {
    return mode;
  }
  void setGlide(GlideMode g){
    glideMode = g;
  }
  GlideMode getGlide() const {
    return glideMode;
  }
  /** Portamento time constant: the key is 1 - 1/e of the way after seconds */
  void setGlideTime(float seconds){
    glideTime = seconds;
    glideCoeff = blockCoeff(seconds, sr, coeffBlock);
  }
  float getGlideTime() const {
    return glideTime;
  }
  void setPortamento(bool on){
    portamento = on;
  }
  /** Time constant of the bend, pressure and slide smoothing */
  void setSmoothingTime(float seconds){
    smoothTime = seconds;
    smoothCoeff = blockCoeff(seconds, sr, coeffBlock);
  }
  void setFadeTime(float seconds){
    fadeLength = (size_t)(seconds*sr + 0.5f);
  }
  size_t getFadeLength() const {
    return fadeLength;
  }
  void setRingTime(float seconds){
    ringSamples = (uint32_t)(seconds*sr);
  }
  void setSlideDefault(float value){
    slideDefault = value;
    for(int ch=0; ch<Mpe::CHANNELS; ++ch)
      this->note_modulation[ch] = value;
  }
  void setMpe(bool on){
    mpe = on;
  }
  bool isMpe() const {
    return mpe;
  }
  bool isPortamento() const {
    return portamento;
  }
  float getSmoothingTime() const {
    return smoothTime;
  }
  uint32_t getRingSamples() const {
    return ringSamples;
  }
  float getSlideDefault() const {
    return slideDefault;
  }
  /** Master Channel bend range, semitones (an MPE Configuration Message sets 2) */
  void setZoneBendRange(float semitones){
    Allocator::setPitchBendRange(semitones);
  }
  float getZoneBendRange(){
    return Allocator::getPitchBendRange()*8192;
  }
  /** Member Channel bend range, semitones (an MPE Configuration Message sets 48) */
  void setNoteBendRange(float semitones){
    this->note_pitchbend_range = semitones;
  }
  float getNoteBendRange() const {
    return this->note_pitchbend_range;
  }
  /** A VOICE_CFG_SETTING record's setting, in its unit; false if unknown or out of range */
  bool applySetting(uint8_t id, uint16_t v){
    switch(id){
    case VOICE_SET_MODE:
      if(v > VOICE_LEGATO)
	return false;
      setMode((VoiceMode)v);
      return true;
    case VOICE_SET_GLIDE:
      if(v > GLIDE_LEGATO)
	return false;
      setGlide((GlideMode)v);
      return true;
    case VOICE_SET_GLIDE_TIME:
      setGlideTime(v*0.001f);
      return true;
    case VOICE_SET_PORTAMENTO:
      setPortamento(v != 0);
      return true;
    case VOICE_SET_VELOCITY_CURVE:
      if(v > VELOCITY_FIXED)
	return false;
      setVelocityCurve((VelocityCurveType)v);
      return true;
    case VOICE_SET_VELOCITY_RANGE:
      setDynamicRange(v*0.01f);
      return true;
    case VOICE_SET_ZONE_BEND_RANGE:
      setZoneBendRange(v*0.01f);
      return true;
    case VOICE_SET_NOTE_BEND_RANGE:
      setNoteBendRange(v*0.01f);
      return true;
    case VOICE_SET_MPE:
      setMpe(v != 0);
      return true;
    case VOICE_SET_FADE_TIME:
      setFadeTime(v*0.00001f);
      return true;
    case VOICE_SET_RING_TIME:
      setRingTime(v*0.001f);
      return true;
    case VOICE_SET_SMOOTHING_TIME:
      setSmoothingTime(v*0.00001f);
      return true;
    case VOICE_SET_SLIDE_DEFAULT:
      if(v > 127)
	return false;
      setSlideDefault(v/127.0f);
      return true;
    }
    return false;
  }
  /** A .cfg record (applyVoiceCfg()): true if it was a setting this took */
  bool applyRecord(const VoiceCfgRecord& r){
    return r.getTag() == VOICE_CFG_SETTING && applySetting(r.getId(), r.getWord());
  }

  void process(MidiMessage msg){
    if(!mpe && msg.getStatus() >= NOTE_OFF && msg.getStatus() < SYSEX)
      msg.data[1] = (msg.data[1] & MIDI_STATUS_MASK) | (this->master_channel - 1);
    Mpe::process(msg);
  }
  void noteOn(MidiMessage msg){
    if(mode != VOICE_POLY){
      monoNoteOn(msg);
      return;
    }
    bool legato = anyHeld();
    uint8_t idx = findVoice(msg);
    Slot& s = slots[idx];
    bool wasAudible = audible(s);
    // a note stolen before it has sounded the fade length sounds on, gate
    // open, until its fade: closed now, a voice not yet rendered never opens
    if(s.state == Slot::ACTIVE)
      s.gateHeld = wasAudible && s.sounded < fadeLength;
    this->take(idx, this->isMasterChannel(msg) ? Mpe::NO_CHANNEL : msg.getChannel(), msg);
    start(idx, wasAudible, legato);
  }
  void noteOff(MidiMessage msg){
    if(mode != VOICE_POLY)
      monoNoteOff(msg);
    else
      Mpe::noteOff(msg);
    if(!this->isMasterChannel(msg))
      resetChannel(msg.getChannel());
  }
  void controlChange(MidiMessage msg){
    if(msg.getControllerNumber() == MIDI_ALL_NOTES_OFF){
      // VoiceAllocator::allNotesOff() is not virtual: it would leave the
      // allocator's held notes and the mono stack as they were
      allNotesOff();
      return;
    }
    if(this->isMasterChannel(msg)){
      switch(msg.getControllerNumber()){
      case MIDI_CC_PORTAMENTO:
	portamento = msg.getControllerValue() > 63;
	return;
      case MIDI_CC_PORTAMENTO_TIME: {
	// 0 to 2 s, square law
	float x = msg.getControllerValue()/127.0f;
	setGlideTime(2*x*x);
	return;
      }
      }
    }
    Mpe::controlChange(msg);
  }
  void allNotesOff(){
    stackSize = 0;
    for(int i=0; i<VOICES; ++i)
      this->held[i] = false;
    Allocator::allNotesOff();
  }

  /** Render every sounding voice, summed, into output */
  void generate(FloatArray output){
    MonoMix mix = { output, buffer.subArray(0, output.getSize()) };
    render(mix, output.getSize());
  }
  /**
   * Render every sounding voice, summed, into left and right, from voices
   * with generate(FloatArray left, FloatArray right). Needs the second
   * buffer: create(sr, blocksize, 2).
   */
  void generate(FloatArray left, FloatArray right){
    size_t len = left.getSize();
    StereoMix mix = { left, right, buffer.subArray(0, len), bufferRight.subArray(0, len) };
    render(mix, len);
  }

  /** channels 2 adds the buffer the stereo generate() needs */
  static VoiceFramework<Voice, VOICES>* create(float sr, size_t blocksize, int channels = 1){
    return new VoiceFramework<Voice, VOICES>(sr, FloatArray::create(blocksize),
      channels > 1 ? FloatArray::create(blocksize) : FloatArray());
  }
  static void destroy(VoiceFramework<Voice, VOICES>* obj){
    FloatArray::destroy(obj->buffer);
    FloatArray::destroy(obj->bufferRight);
    delete obj;
  }
};

/**
 * Macro knobs and a two-snapshot morph over N parameters (ParamResponse).
 * Each parameter's setting is its morphed base, the snapshots' mix at the
 * morph position, plus the sum over the MACROS macros of depth x macro
 * value, clamped to [0, 1]; update() writes it, at a block start, with
 * setValue() (so the parameter's own knob takes over from it, as from a
 * preset) whenever it changes. A macro is a ParamResponse knob of its own
 * on [0, 1] (PARAM_SNAP, takeover on): setMacroControl() reads its knob,
 * setMacro() sets it from a preset, after which the knob picks up only once
 * it reaches the value.
 *
 * Memory: create() allocates the object and its macros' ParamResponses.
 */
template<int MACROS, int N>
class VoiceMacros {
protected:
  ParamResponse* macro[MACROS];
  ParamResponse* param[N];
  float depth[MACROS][N];
  float snapshot[2][N];
  float written[N];
  float morph = 0;
  int count = 0;
public:
  VoiceMacros(float sr){
    for(int m=0; m<MACROS; ++m){
      macro[m] = ParamResponse::create(PARAM_SNAP, 0, 1, 0, sr);
      for(int i=0; i<N; ++i)
	depth[m][i] = 0;
    }
  }
  ~VoiceMacros(){
    for(int m=0; m<MACROS; ++m)
      ParamResponse::destroy(macro[m]);
  }
  /** Add a parameter, both snapshots at its setting; its index, or N if full */
  int add(ParamResponse* p){
    if(count >= N)
      return N;
    param[count] = p;
    snapshot[0][count] = snapshot[1][count] = written[count] = p->getTarget();
    return count++;
  }
  int getSize() const {
    return count;
  }
  /** How far macro m moves parameter i over the macro's range, -1 to 1 */
  void setDepth(int m, int i, float d){
    if(m >= 0 && m < MACROS && i >= 0 && i < N)
      depth[m][i] = d;
  }
  float getDepth(int m, int i) const {
    return depth[m][i];
  }
  ParamResponse* getMacro(int m){
    return macro[m];
  }
  void setMacroControl(int m, float knob){
    macro[m]->setControl(knob);
  }
  void setMacro(int m, float x){
    macro[m]->setValue(x);
  }
  float getMacroValue(int m) const {
    return macro[m]->getTarget();
  }
  void setSnapshot(int slot, int i, float x){
    if(i >= 0 && i < N)
      snapshot[slot & 1][i] = x;
  }
  float getSnapshot(int slot, int i) const {
    return snapshot[slot & 1][i];
  }
  /** Take the parameters' current settings, less the macros', into a snapshot */
  void store(int slot){
    for(int i=0; i<count; ++i){
      float x = param[i]->getTarget();
      for(int m=0; m<MACROS; ++m)
	x -= depth[m][i]*macro[m]->getTarget();
      snapshot[slot & 1][i] = x;
    }
  }
  /** Morph position in [0, 1] (clamped): 0 snapshot 0, 1 snapshot 1 */
  void setMorph(float m){
    morph = m < 0 ? 0 : (m > 1 ? 1 : m);
  }
  float getMorph() const {
    return morph;
  }
  /** A .cfg record (applyVoiceCfg()): true if it was a depth, snapshot, macro or morph this took */
  bool applyRecord(const VoiceCfgRecord& r){
    uint8_t id = r.getId();
    switch(r.getTag()){
    case VOICE_CFG_DEPTH:
      if((id >> 5) >= MACROS || (id & 0x1f) >= N)
	return false;
      setDepth(id >> 5, id & 0x1f, r.getFixed());
      return true;
    case VOICE_CFG_SNAPSHOT:
      if((id & 0x7f) >= N)
	return false;
      setSnapshot(id >> 7, id & 0x7f, r.getFixed());
      return true;
    case VOICE_CFG_MACRO:
      if(id == VOICE_CFG_MORPH){
	setMorph(r.getFixed());
	return true;
      }
      if(id >= MACROS)
	return false;
      setMacro(id, r.getFixed());
      return true;
    }
    return false;
  }
  /** Parameter i's setting from the morph and the macros */
  float getSetting(int i) const {
    float x = (1 - morph)*snapshot[0][i] + morph*snapshot[1][i];
    for(int m=0; m<MACROS; ++m)
      x += depth[m][i]*macro[m]->getTarget();
    return x < 0 ? 0 : (x > 1 ? 1 : x);
  }
  /** At a block start: advance the macros, write the settings that changed */
  void update(size_t len){
    for(int m=0; m<MACROS; ++m)
      macro[m]->next(len);
    for(int i=0; i<count; ++i){
      float x = getSetting(i);
      if(x != written[i]){
	written[i] = x;
	param[i]->setValue(x);
      }
    }
  }
  static VoiceMacros<MACROS, N>* create(float sr){
    return new VoiceMacros<MACROS, N>(sr);
  }
  static void destroy(VoiceMacros<MACROS, N>* obj){
    delete obj;
  }
};

/**
 * CC echo for editor sync, in the Witch's style: up to N patch parameters,
 * each mapped to a CC, are sent out as that CC when their value changes
 * other than by the CC itself (a knob, a .cfg, the patch), and set from it
 * when it is received, without sending the received value back.
 *
 * A value goes out when it is more than 0.5 + hysteresis (default 0.25) CC
 * steps from the last sent or received, so a knob resting on a step edge
 * doesn't flood the port; the first process() sends every value once (as the
 * Witch's restore()). After a CC is received, the parameter's reading is not
 * echoed until it comes within that distance of the CC's value, or for
 * setHoldBlocks() blocks (default 4) if it never does, since the device
 * may report it a block or more later.
 *
 * P is the patch, or anything with float getParameterValue(PatchParameterId),
 * setParameterValue(PatchParameterId, float) and sendMidi(MidiMessage).
 * Nothing is allocated.
 */
template<int N>
class VoiceCcEcho {
protected:
  uint8_t pid[N];
  uint8_t cc[N];
  uint8_t channel[N];
  float last[N];   // CC value last sent or received, -1 for none yet
  uint16_t hold[N]; // blocks left to wait for a received value
  int count = 0;
  float hysteresis = 0.25f;
  uint16_t holdBlocks = 4;
public:
  VoiceCcEcho(){}
  /** Map parameter p to CC number controller on channel ch (0-based); its index, or N if full */
  int map(uint8_t p, uint8_t controller, uint8_t ch = 0){
    if(count >= N)
      return N;
    pid[count] = p;
    cc[count] = controller & 0x7f;
    channel[count] = ch & 0x0f;
    last[count] = -1;
    hold[count] = 0;
    return count++;
  }
  int getSize() const {
    return count;
  }
  void setHysteresis(float steps){
    hysteresis = steps;
  }
  void setHoldBlocks(uint16_t blocks){
    holdBlocks = blocks;
  }
  /** The index mapped to this CC message, or -1 */
  int find(MidiMessage msg) const {
    if(!msg.isControlChange())
      return -1;
    for(int i=0; i<count; ++i)
      if(cc[i] == msg.getControllerNumber() && channel[i] == msg.getChannel())
	return i;
    return -1;
  }
  /**
   * Parameter i's value (0..1) now, once a block: true, with msg the CC to
   * send, if it should be echoed
   */
  bool update(int i, float value, MidiMessage& msg){
    float x = (value < 0 ? 0 : (value > 1 ? 1 : value))*127;
    bool far = last[i] < 0 || fabsf(x - last[i]) > 0.5f + hysteresis;
    if(hold[i]){
      if(far){
	hold[i]--;
	return false;
      }
      hold[i] = 0;
    }
    if(!far)
      return false;
    uint8_t q = (uint8_t)(x + 0.5f);
    last[i] = q;
    msg = MidiMessage::cc(channel[i], cc[i], q);
    return true;
  }
  /** A CC received for parameter i: it is not echoed */
  void received(int i, uint8_t value){
    last[i] = value;
    hold[i] = holdBlocks;
  }
  /** At a block start: send the mapped parameters that changed */
  template<class P>
  void process(P* patch){
    MidiMessage msg;
    for(int i=0; i<count; ++i)
      if(update(i, patch->getParameterValue((PatchParameterId)pid[i]), msg))
	patch->sendMidi(msg);
  }
  /** A received MIDI message: a mapped CC sets its parameter (true), anything else is left (false) */
  template<class P>
  bool processMidi(P* patch, MidiMessage msg){
    int i = find(msg);
    if(i < 0)
      return false;
    received(i, msg.getControllerValue());
    patch->setParameterValue((PatchParameterId)pid[i], msg.getControllerValue()/127.0f);
    return true;
  }
};

#endif /* __VoiceFramework_h__ */
