#ifndef __VoiceFramework_h__
#define __VoiceFramework_h__

#include <cmath>
#include <cstdint>
#include "FloatArray.h"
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
 *   so the new note is late by the fade, rounded up to whole blocks;
 * - velocity curves (VelocityMap);
 * - an omni mode (setMpe(false)) that takes every channel as the Master
 *   Channel, for a keyboard that isn't MPE.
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
 * A voice released more than setRingTime() ago (default 1 s, set it to at
 * least the voice's release) is not rendered.
 *
 * Memory: create() allocates the object and one block buffer; nothing is
 * allocated while processing. The voices are the caller's (setVoice()).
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
    if(state == ACTIVE)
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
    s.state = Slot::ACTIVE;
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
    if(s.state == Slot::FADING)
      return; // the fade in progress starts the latest note
    if(wasAudible){
      s.state = Slot::FADING;
      s.fadePos = 0;
    }else{
      begin(s);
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
public:
  VoiceFramework(float sr, FloatArray buffer) : buffer(buffer), sr(sr) {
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
    uint8_t idx = this->findFreeVoice(msg); // the voice Mpe::noteOn() takes
    bool wasAudible = audible(slots[idx]);
    Mpe::noteOn(msg);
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
    size_t len = output.getSize();
    updateCoefficients(len);
    output.clear();
    FloatArray buf = buffer.subArray(0, len);
    for(int i=0; i<VOICES; ++i){
      Slot& s = slots[i];
      if(s.state == Slot::IDLE)
	continue;
      if(s.state == Slot::FADING){
	// the old note's controls stay as they were
	s.voice->generate(buf);
	float* b = buf.getData();
	for(size_t k=0; k<len; ++k){
	  size_t p = s.fadePos + k;
	  b[k] *= p < fadeLength ? 0.5f + 0.5f*cosf((float)M_PI*p/fadeLength) : 0;
	}
	output.add(buf);
	s.fadePos += len;
	if(s.fadePos >= fadeLength)
	  begin(s);
	continue;
      }
      approach(s.key, s.getNote(), glideCoeff, 1e-4f);
      approach(s.bendNow, s.getPitchBend(), smoothCoeff, 1e-5f);
      approach(s.pressureNow, s.pressure, smoothCoeff, 1e-6f);
      approach(s.slideNow, s.slide, smoothCoeff, 1e-6f);
      applyControls(s);
      s.voice->generate(buf);
      output.add(buf);
      if(!s.held){
	s.age += len;
	if(s.age >= ringSamples)
	  s.state = Slot::IDLE;
      }
    }
  }

  static VoiceFramework<Voice, VOICES>* create(float sr, size_t blocksize){
    return new VoiceFramework<Voice, VOICES>(sr, FloatArray::create(blocksize));
  }
  static void destroy(VoiceFramework<Voice, VOICES>* obj){
    FloatArray::destroy(obj->buffer);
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

#endif /* __VoiceFramework_h__ */
