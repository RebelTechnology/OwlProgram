#include "TestPatch.hpp"
#include "VoiceFramework.h"

/*
 * Unit tests for VoiceFramework (VoiceFramework.h): MPE routing of per-note
 * bend, pressure and slide with their smoothing, initial values, release
 * freeze, more member channels than voices, stealing with a fade, glide,
 * mono and legato play, velocity curves, omni mode, and VoiceMacros' macros,
 * morph and takeover. Channels in comments are 1-based; the MidiMessage
 * constructors take 0-based channels.
 */
class FrameworkMockVoice {
public:
  float frequency = 0;
  float gain = 0;
  float pressure = 0;
  float modulation = 0;
  bool gated = false;
  int gates = 0;
  int triggers = 0;
  int resets = 0;
  float level = 1; // what generate() writes
  void setFrequency(float f){ frequency = f; }
  void setGain(float g){ gain = g; }
  void setPressure(float p){ pressure = p; }
  void setModulation(float m){ modulation = m; }
  void gate(bool on){ if(on && !gated) gates++; gated = on; }
  void trigger(){ triggers++; }
  void reset(){ resets++; }
  void generate(FloatArray out){
    out.setAll(level);
  }
};

static float keyHz(float note){
  return 440 * exp2f((note - 69) / 12);
}

template<int VOICES>
struct Rig {
  typedef VoiceFramework<FrameworkMockVoice, VOICES> Framework;
  static const int BLOCK = 64;
  Framework* vf;
  FrameworkMockVoice voice[VOICES];
  FloatArray out;
  Rig(){
    vf = Framework::create(48000, BLOCK);
    for(int i=0; i<VOICES; ++i)
      vf->setVoice(i, &voice[i]);
    out = FloatArray::create(BLOCK);
  }
  ~Rig(){
    Framework::destroy(vf);
    FloatArray::destroy(out);
  }
  void run(int blocks = 1){
    for(int i=0; i<blocks; ++i)
      vf->generate(out);
  }
  void send(MidiMessage msg){
    vf->process(msg);
  }
  void mpeZone(){
    // MPE Configuration Message, lower zone, 15 member channels
    send(MidiMessage::cc(0, MIDI_CC_RPN_MSB, 0));
    send(MidiMessage::cc(0, MIDI_CC_RPN_LSB, MIDI_RPN_MPE_CONFIGURATION));
    send(MidiMessage::cc(0, MIDI_CC_DATAENTRY_MSB, 15));
  }
  // the voice sounding this frequency, or -1
  int find(float hz){
    for(int i=0; i<VOICES; ++i)
      if(vf->getSlot(i).held && fabsf(voice[i].frequency - hz) < hz*1e-3f)
	return i;
    return -1;
  }
  int held(){
    int n = 0;
    for(int i=0; i<VOICES; ++i)
      n += vf->getSlot(i).held;
    return n;
  }
};

class VoiceFrameworkTestPatch : public TestPatch {
public:
  VoiceFrameworkTestPatch(){
    {
      TEST("note-on reaches a voice with frequency, gain and gate");
      Rig<4> r;
      r.send(MidiMessage::note(0, 69, 127));
      r.run();
      int v = r.find(440);
      CHECK(v >= 0);
      if(v >= 0){
	CHECK(r.voice[v].gated);
	CHECK_CLOSE(r.voice[v].gain, 1.0f, 1e-5);
	CHECK_EQUAL(r.voice[v].resets, 1);
      }
      r.send(MidiMessage::note(0, 69, 0));
      CHECK_EQUAL(r.held(), 0);
      if(v >= 0){
	CHECK(!r.voice[v].gated);
      }
    }
    {
      TEST("per-note bend, pressure and slide on the note's voice only");
      Rig<4> r;
      r.mpeZone();
      r.vf->setSmoothingTime(0);
      r.send(MidiMessage::note(1, 60, 100)); // channel 2
      r.send(MidiMessage::note(2, 67, 100)); // channel 3
      r.run();
      int a = r.find(keyHz(60)), b = r.find(keyHz(67));
      CHECK(a >= 0 && b >= 0 && a != b);
      if(a >= 0 && b >= 0){
	// +12 semitones on channel 2, range 48: 8192 + 8192/4
	r.send(MidiMessage::pb(1, 2048));
	r.send(MidiMessage::cp(1, 64));
	r.send(MidiMessage::cc(1, MIDI_CC_FREQ_CUTOFF, 127));
	r.run();
	CHECK_CLOSE(r.voice[a].frequency, keyHz(72), 0.01);
	CHECK_CLOSE(r.voice[a].pressure, 0.5f, 1e-6);
	CHECK_CLOSE(r.voice[a].modulation, 1.0f, 1e-6);
	CHECK_CLOSE(r.voice[b].frequency, keyHz(67), 0.01);
	CHECK_EQUAL(r.voice[b].pressure, 0);
	CHECK_CLOSE(r.voice[b].modulation, 64/127.0f, 1e-6);
	// a zone bend (range 2) moves both
	r.send(MidiMessage::pb(0, 8191));
	r.run();
	CHECK_CLOSE(r.voice[a].frequency, keyHz(72 + 2*8191/8192.0f), 0.01);
	CHECK_CLOSE(r.voice[b].frequency, keyHz(67 + 2*8191/8192.0f), 0.01);
      }
    }
    {
      TEST("bend smoothing: one-pole per block, time constant in seconds");
      Rig<2> r;
      r.mpeZone();
      r.vf->setSmoothingTime(0.01f);
      r.send(MidiMessage::note(1, 60, 100));
      r.run();
      r.send(MidiMessage::pb(1, 2048)); // +12
      // 480 samples = one time constant: 1 - 1/e of the way, 64 x 7.5 blocks
      r.run(7);
      float semis = 12*log2f(r.voice[0].frequency/keyHz(60));
      CHECK(semis > 12*(1 - expf(-448/480.0f)) - 0.01f);
      CHECK(semis < 12*(1 - expf(-448/480.0f)) + 0.01f);
      r.run(200);
      CHECK_CLOSE(r.voice[0].frequency, keyHz(72), 0.01);
    }
    {
      TEST("a new note starts from its own bend, not the voice's last");
      Rig<1> r;
      r.mpeZone();
      r.vf->setSmoothingTime(0.05f);
      r.vf->setRingTime(0);
      r.send(MidiMessage::pb(1, 2048));
      r.send(MidiMessage::note(1, 60, 100));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(72), 0.01);
      r.send(MidiMessage::note(1, 60, 0));
      r.run();
      r.send(MidiMessage::pb(2, 0));
      r.send(MidiMessage::note(2, 64, 100));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(64), 0.01);
    }
    {
      TEST("a member channel's pressure and slide reset at its note-off");
      Rig<2> r;
      r.mpeZone();
      r.vf->setSmoothingTime(0);
      r.send(MidiMessage::note(2, 64, 100));
      r.send(MidiMessage::cp(2, 127));
      r.send(MidiMessage::cc(2, MIDI_CC_FREQ_CUTOFF, 127));
      r.run();
      int a = r.find(keyHz(64));
      r.send(MidiMessage::note(2, 64, 0));
      r.run();
      // the released note keeps its own values
      if(a >= 0){
	CHECK_CLOSE(r.voice[a].pressure, 127/128.0f, 1e-6);
	CHECK_CLOSE(r.voice[a].modulation, 1, 1e-6);
      }
      r.send(MidiMessage::note(2, 64, 100)); // no initial values
      r.run(4);
      int b = r.find(keyHz(64));
      CHECK(b >= 0);
      if(b >= 0){
	CHECK_EQUAL(r.voice[b].pressure, 0);
	CHECK_CLOSE(r.voice[b].modulation, 64/127.0f, 1e-6);
      }
    }
    {
      TEST("release freeze: a released note ignores its channel's next note's bends");
      Rig<4> r;
      r.mpeZone();
      r.vf->setSmoothingTime(0);
      r.send(MidiMessage::note(1, 60, 100));
      r.run();
      int a = r.find(keyHz(60));
      r.send(MidiMessage::note(1, 60, 0));
      r.send(MidiMessage::note(1, 67, 100));
      r.send(MidiMessage::pb(1, 2048));
      r.run();
      int b = r.find(keyHz(79));
      CHECK(a >= 0 && b >= 0 && a != b);
      if(a >= 0){
	CHECK_CLOSE(r.voice[a].frequency, keyHz(60), 0.01);
      }
    }
    {
      TEST("more member channels than voices: no two held notes share a voice");
      Rig<4> r;
      r.mpeZone();
      for(int k=1; k<15; ++k){
	r.send(MidiMessage::note(1, 60, 100));
	r.send(MidiMessage::note(1+k, 67, 100));
	r.run(3); // past the steal fades of voices still ringing
	CHECK_EQUAL(r.held(), 2);
	int a = r.find(keyHz(60)), b = r.find(keyHz(67));
	CHECK(a >= 0 && b >= 0 && a != b);
	r.send(MidiMessage::pb(1+k, 2048));
	r.run();
	CHECK(r.find(keyHz(60)) == a);
	r.send(MidiMessage::note(1+k, 67, 0));
	r.send(MidiMessage::note(1, 60, 0));
	r.send(MidiMessage::pb(1+k, 0));
	r.run();
      }
    }
    {
      TEST("steal: the oldest note fades out over the fade time, then the new one starts");
      Rig<2> r;
      r.vf->setFadeTime(128/48000.0f);
      r.send(MidiMessage::note(0, 60, 100));
      r.run();
      r.send(MidiMessage::note(0, 64, 100));
      r.run();
      r.send(MidiMessage::note(0, 67, 100)); // steals 60's voice
      int v = r.find(keyHz(60));
      CHECK(v >= 0); // still rendered with its old pitch
      CHECK(r.vf->getSlot(v).state == Rig<2>::Framework::Slot::FADING);
      r.run();
      // voice v fades 1 -> 0.5 over this block, the other adds 1
      CHECK_CLOSE(r.out[0], 2.0f, 1e-6);
      CHECK_CLOSE(r.out[32], 1 + 0.5f + 0.5f*cosf(M_PI*32/128), 1e-5);
      CHECK_CLOSE(r.out[63], 1 + 0.5f + 0.5f*cosf(M_PI*63/128), 1e-5);
      r.run();
      CHECK_CLOSE(r.out[127-64], 1 + 0.5f + 0.5f*cosf(M_PI*127/128), 1e-5);
      // after the fade the new note starts
      CHECK_CLOSE(r.voice[v].frequency, keyHz(67), 0.01);
      CHECK_EQUAL(r.voice[v].resets, 2);
      CHECK(r.voice[v].gated);
      r.run();
      CHECK_CLOSE(r.out[0], 2.0f, 1e-6);
    }
    {
      TEST("a voice released past its ring time starts at once and stops rendering");
      Rig<1> r;
      r.vf->setRingTime(256/48000.0f);
      r.send(MidiMessage::note(0, 60, 100));
      r.run();
      r.send(MidiMessage::note(0, 60, 0));
      r.run(4);
      CHECK(!r.vf->isActive(0));
      r.run();
      CHECK_EQUAL(r.out[0], 0);
      r.send(MidiMessage::note(0, 62, 100));
      CHECK(r.vf->getSlot(0).state == Rig<1>::Framework::Slot::ACTIVE);
      CHECK_CLOSE(r.voice[0].frequency, keyHz(62), 0.01);
    }
    {
      TEST("glide: always, from the last note, time constant in seconds");
      Rig<2> r;
      r.vf->setGlide(GLIDE_ALWAYS);
      r.vf->setGlideTime(0.01f);
      r.send(MidiMessage::note(0, 60, 100));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(60), 0.01); // the first note doesn't glide
      r.send(MidiMessage::note(0, 60, 0));
      r.send(MidiMessage::note(0, 72, 100));
      int v = -1;
      r.run();
      for(int i=0; i<2; ++i)
	if(r.vf->getSlot(i).held) v = i;
      CHECK(v >= 0);
      if(v >= 0){
	float semis = 12*log2f(r.voice[v].frequency/keyHz(60));
	CHECK_CLOSE(semis, 12*(1 - expf(-64/480.0f)), 0.01);
	r.run(100);
	CHECK_CLOSE(r.voice[v].frequency, keyHz(72), 0.01);
      }
      // CC65 off: no glide
      r.send(MidiMessage::cc(0, MIDI_CC_PORTAMENTO, 0));
      r.send(MidiMessage::note(0, 72, 0));
      r.send(MidiMessage::note(0, 48, 100));
      r.run(3);
      CHECK(r.find(keyHz(48)) >= 0);
    }
    {
      TEST("glide legato: only between overlapping notes");
      Rig<2> r;
      r.vf->setGlide(GLIDE_LEGATO);
      r.vf->setGlideTime(0.01f);
      r.send(MidiMessage::note(0, 60, 100));
      r.send(MidiMessage::note(0, 60, 0));
      r.send(MidiMessage::note(0, 64, 100));
      r.run();
      CHECK(r.find(keyHz(64)) >= 0); // detached: no glide
      r.send(MidiMessage::note(0, 67, 100));
      r.run();
      CHECK(r.find(keyHz(67)) < 0); // overlapping: gliding from 64
    }
    {
      TEST("mono: last-note priority, retriggers, returns to the held note");
      Rig<1> r;
      r.vf->setMode(VOICE_MONO);
      r.send(MidiMessage::note(0, 60, 100));
      r.run();
      r.send(MidiMessage::note(0, 64, 100));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(64), 0.01);
      CHECK_EQUAL(r.voice[0].triggers, 1);
      r.send(MidiMessage::note(0, 64, 0));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(60), 0.01);
      CHECK_EQUAL(r.voice[0].triggers, 2);
      CHECK(r.voice[0].gated);
      r.send(MidiMessage::note(0, 60, 0));
      CHECK(!r.voice[0].gated);
    }
    {
      TEST("legato: an overlapping note changes pitch without a retrigger, and glides");
      Rig<1> r;
      r.vf->setMode(VOICE_LEGATO);
      r.vf->setGlide(GLIDE_LEGATO);
      r.vf->setGlideTime(0.01f);
      r.send(MidiMessage::note(0, 60, 100));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(60), 0.01);
      float gain = r.voice[0].gain;
      r.send(MidiMessage::note(0, 72, 20));
      r.run();
      CHECK_EQUAL(r.voice[0].triggers, 0);
      CHECK_EQUAL(r.voice[0].gates, 1);
      CHECK_EQUAL(r.voice[0].gain, gain);
      float semis = 12*log2f(r.voice[0].frequency/keyHz(60));
      CHECK_CLOSE(semis, 12*(1 - expf(-64/480.0f)), 0.01);
      r.run(100);
      CHECK_CLOSE(r.voice[0].frequency, keyHz(72), 0.01);
      r.send(MidiMessage::note(0, 72, 0));
      r.run(100);
      CHECK_CLOSE(r.voice[0].frequency, keyHz(60), 0.01);
      CHECK(r.voice[0].gated);
    }
    {
      TEST("mono MPE: the sounding note's channel bends it");
      Rig<1> r;
      r.mpeZone();
      r.vf->setMode(VOICE_LEGATO);
      r.vf->setSmoothingTime(0);
      r.send(MidiMessage::note(1, 60, 100));
      r.send(MidiMessage::note(2, 64, 100));
      r.send(MidiMessage::pb(1, 2048));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(64), 0.01);
      r.send(MidiMessage::pb(2, 2048));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(76), 0.01);
      r.send(MidiMessage::note(2, 64, 0));
      r.run();
      CHECK_CLOSE(r.voice[0].frequency, keyHz(72), 0.01); // back to 60, bent +12
    }
    {
      TEST("velocity curves: dynamic range and shape");
      VelocityMap m;
      m.setDynamicRange(48);
      VelocityCurveType curves[] = { VELOCITY_DLS, VELOCITY_DB, VELOCITY_LINEAR };
      for(VelocityCurveType c : curves){
	m.setCurve(c);
	CHECK_CLOSE(m.gain(127), 1, 1e-5);
	CHECK_CLOSE(20*log10f(m.gain(1)), -48, 1e-3);
	float last = 0;
	for(int v=1; v<128; ++v){
	  CHECK(m.gain(v) > last);
	  last = m.gain(v);
	}
      }
      m.setCurve(VELOCITY_DB);
      CHECK_CLOSE(20*log10f(m.gain(64)), -48*63/126.0f, 1e-3);
      m.setCurve(VELOCITY_FIXED);
      CHECK_EQUAL(m.gain(1), 1);
      Rig<1> r;
      r.vf->setDynamicRange(48);
      r.vf->setVelocityCurve(VELOCITY_DB);
      r.send(MidiMessage::note(0, 60, 1));
      CHECK_CLOSE(20*log10f(r.voice[0].gain), -48, 1e-3);
    }
    {
      TEST("omni: every channel plays as the Master Channel");
      Rig<2> r;
      r.vf->setMpe(false);
      r.vf->setSmoothingTime(0);
      r.send(MidiMessage::note(4, 60, 100));
      r.send(MidiMessage::pb(4, 8191)); // zone range 2
      r.run();
      CHECK(r.find(keyHz(62)) >= 0);
      r.send(MidiMessage::note(4, 60, 0));
      CHECK_EQUAL(r.held(), 0);
    }
    {
      TEST("All Notes Off ends every note and empties the mono stack");
      Rig<1> r;
      r.vf->setMode(VOICE_MONO);
      r.send(MidiMessage::note(0, 60, 100));
      r.send(MidiMessage::note(0, 64, 100));
      r.send(MidiMessage::cc(0, MIDI_ALL_NOTES_OFF, 0));
      CHECK(!r.voice[0].gated);
      r.send(MidiMessage::note(0, 67, 100));
      r.send(MidiMessage::note(0, 67, 0));
      CHECK(!r.voice[0].gated); // not back to 64 or 60
    }
    {
      TEST("sustain holds released notes until the pedal is up");
      Rig<2> r;
      r.send(MidiMessage::cc(0, MIDI_CC_SUSTAIN, 127));
      r.send(MidiMessage::note(0, 60, 100));
      r.send(MidiMessage::note(0, 60, 0));
      CHECK(r.voice[0].gated || r.voice[1].gated);
      r.send(MidiMessage::cc(0, MIDI_CC_SUSTAIN, 0));
      CHECK(!r.voice[0].gated && !r.voice[1].gated);
    }
    {
      TEST("macros, morph and takeover over ParamResponse");
      const float SR = 48000;
      ParamResponse* p = ParamResponse::create(PARAM_SNAP, 0, 1, 0.2f, SR);
      ParamResponse* q = ParamResponse::create(PARAM_SNAP, 0, 1, 0.4f, SR);
      VoiceMacros<3, 4>* vm = VoiceMacros<3, 4>::create(SR);
      CHECK_EQUAL(vm->add(p), 0);
      CHECK_EQUAL(vm->add(q), 1);
      vm->setSnapshot(1, 0, 0.6f);
      vm->setSnapshot(1, 1, 0.0f);
      vm->setMorph(0.5f);
      vm->update(64);
      p->next(64); q->next(64);
      CHECK_CLOSE(p->getValue(), 0.4f, 1e-6);
      CHECK_CLOSE(q->getValue(), 0.2f, 1e-6);
      // macro 0 moves p up and q down
      vm->setDepth(0, 0, 0.5f);
      vm->setDepth(0, 1, -0.5f);
      vm->setMacroControl(0, 0.4f);
      vm->update(64);
      p->next(64); q->next(64);
      CHECK_CLOSE(p->getValue(), 0.6f, 1e-6);
      CHECK_CLOSE(q->getValue(), 0.0f, 1e-6);
      // p's own knob is locked out until it reaches the macro's setting
      CHECK(p->isLocked());
      p->setControl(0.9f);
      p->next(64);
      CHECK_CLOSE(p->getValue(), 0.6f, 1e-6);
      // a preset sets the macro: its knob, at 0.4, waits for 0.8
      vm->setMacro(0, 0.8f);
      vm->setMacroControl(0, 0.4f);
      vm->update(64);
      CHECK_CLOSE(vm->getMacroValue(0), 0.8f, 1e-6);
      vm->setMacroControl(0, 0.7f);
      vm->update(64);
      CHECK_CLOSE(vm->getMacroValue(0), 0.8f, 1e-6);
      // crossing 0.8 picks it up
      vm->setMacroControl(0, 0.81f);
      vm->update(64);
      CHECK_CLOSE(vm->getMacroValue(0), 0.81f, 1e-6);
      // clamped to [0, 1]
      CHECK_CLOSE(vm->getSetting(0), 0.4f + 0.405f, 1e-6);
      CHECK_EQUAL(vm->getSetting(1), 0);
      // store() takes the settings net of the macros
      vm->setMorph(0);
      vm->store(0);
      CHECK_CLOSE(vm->getSnapshot(0, 0), 0.4f, 1e-5);
      VoiceMacros<3, 4>::destroy(vm);
      ParamResponse::destroy(p);
      ParamResponse::destroy(q);
    }
  }
};
