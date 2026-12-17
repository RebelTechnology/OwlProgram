#include "TestPatch.hpp"
#include "VoiceFramework.h"

/*
 * Unit tests for VoiceFramework (VoiceFramework.h): MPE routing of per-note
 * bend, pressure and slide with their smoothing, initial values, release
 * freeze, more member channels than voices, stealing with a fade (mono and
 * stereo, and steals faster than the fade), the voice limit, glide, mono and legato play, velocity curves, omni mode, and
 * VoiceMacros' macros, morph and takeover. Channels in comments are 1-based; the MidiMessage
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

// right at half the left: a gain scales both exactly, so a fade applied the
// same to both channels keeps right exactly half of left
class FrameworkStereoMockVoice : public FrameworkMockVoice {
public:
  void generate(FloatArray left, FloatArray right){
    left.setAll(level);
    right.setAll(0.5f*level);
  }
};

static float keyHz(float note){
  return 440 * exp2f((note - 69) / 12);
}

template<int VOICES, int BLOCK_SIZE = 64>
struct Rig {
  typedef VoiceFramework<FrameworkMockVoice, VOICES> Framework;
  static const int BLOCK = BLOCK_SIZE;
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

// A patch's applyRecord(): the framework's and the macros' records, then
// parameters and MIDI as a patch handles them
template<class Framework, class Macros>
struct CfgTarget {
  Framework* vf;
  Macros* macros;
  float param[64];
  int params = 0;
  int midi = 0;
  CfgTarget(Framework* vf, Macros* macros) : vf(vf), macros(macros) {
    for(int i=0; i<64; ++i)
      param[i] = -1;
  }
  void applyRecord(const VoiceCfgRecord& r){
    if(vf->applyRecord(r) || macros->applyRecord(r))
      return;
    if(r.isParameter() && r.getId() < 64){
      param[r.getId()] = r.getFixed();
      params++;
    }else if(r.isMidi()){
      vf->process(r.getMidiMessage());
      midi++;
    }
  }
};

// Parameters as the device keeps them, 12-bit (Patch::setParameterValue),
// and the MIDI sent
struct EchoMockPatch {
  int16_t value[8] = {};
  MidiMessage sent[16];
  int count = 0;
  float getParameterValue(PatchParameterId pid){
    return value[pid]/4096.0f;
  }
  void setParameterValue(PatchParameterId pid, float v){
    value[pid] = (int16_t)(v*4096);
  }
  void knob(PatchParameterId pid, float v){
    value[pid] = (int16_t)(v*4096);
  }
  void sendMidi(MidiMessage msg){
    if(count < 16)
      sent[count] = msg;
    count++;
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
      TEST("stereo: a steal fades both channels the same, as the mono generate() does");
      typedef VoiceFramework<FrameworkStereoMockVoice, 2> Stereo;
      const int BLOCK = Rig<2>::BLOCK;
      Rig<2> mono;
      Stereo* vf = Stereo::create(48000, BLOCK, 2);
      FrameworkStereoMockVoice voice[2];
      for(int i=0; i<2; ++i)
	vf->setVoice(i, &voice[i]);
      FloatArray left = FloatArray::create(BLOCK);
      FloatArray right = FloatArray::create(BLOCK);
      mono.vf->setFadeTime(128/48000.0f);
      vf->setFadeTime(128/48000.0f);
      MidiMessage notes[3] = { MidiMessage::note(0, 60, 100), MidiMessage::note(0, 64, 100),
			       MidiMessage::note(0, 67, 100) };
      bool same = true;
      bool half = true;
      bool faded = false;
      for(int b=0; b<6; ++b){
	if(b < 3){
	  mono.send(notes[b]);
	  vf->process(notes[b]);
	}
	for(int i=0; i<2; ++i)
	  faded |= vf->getSlot(i).state == Stereo::Slot::FADING;
	mono.run();
	vf->generate(left, right);
	for(int k=0; k<BLOCK; ++k){
	  same &= left[k] == mono.out[k];
	  half &= right[k] == 0.5f*left[k];
	}
      }
      CHECK(faded);
      CHECK(same);
      CHECK(half);
      CHECK_CLOSE(right[0], 1.0f, 1e-6); // both voices sound after the fade
      Stereo::destroy(vf);
      FloatArray::destroy(left);
      FloatArray::destroy(right);
    }
    {
      TEST("steal storm: 2 voices, block 128, a steal every 48 samples: the newest note sounds");
      // gen_midi_fixtures.py's storm at a voice's 96 samples a steal, less
      // than the 144-sample fade: each note sounds the fade length before
      // its fade, which no steal restarts, and then the newest note starts;
      // the steal's note-off reaches the voice when its fade begins
      Rig<2, 128> r;
      r.mpeZone();
      CHECK_EQUAL(r.vf->getFadeLength(), 144);
      int given[2] = { -1, -1 }; // the last note each voice was given
      int t = 0, n = 0, starts = 0, stale = 0;
      bool tails = true, gates = true;
      // at sample 127: both voices whole, then 111 samples into their fade
      // (16 more of sounding first), then silent until the fade's end
      const float tail[3] = { 2, 1 + cosf(M_PI*111/144), 0 };
      for(int b=0; b<24; ++b){
	for(; t < (b+1)*Rig<2, 128>::BLOCK; t += 48, ++n){
	  int ch = 1 + n % 15;
	  MidiMessage on = MidiMessage::note(ch, 36 + 3*ch, 100);
	  r.send(MidiMessage::note(ch, 36 + 3*ch, 0));
	  given[r.vf->findFreeVoice(on)] = 36 + 3*ch;
	  r.send(on);
	}
	int resets[2] = { r.voice[0].resets, r.voice[1].resets };
	r.run();
	tails &= fabsf(r.out[127] - tail[b % 3]) < 1e-5f;
	// gate open through the sounding block, closed in the fade, open again
	// for the next note at the fade's end
	if(b >= 3)
	  gates &= r.voice[0].gated == (b % 3 != 1) && r.voice[1].gated == (b % 3 != 1);
	for(int i=0; i<2; ++i){
	  if(r.voice[i].resets != resets[i]){
	    // a fade's end starts the newest note given to the voice
	    starts++;
	    stale += fabsf(r.voice[i].frequency - keyHz(given[i])) > 0.01f;
	  }
	}
      }
      CHECK(tails);
      CHECK(gates);
      CHECK_EQUAL(starts, 16); // each voice every third block, from block 2
      CHECK_EQUAL(stale, 0);
    }
    {
      TEST("voice limit 2 of 4: the newest two of four held notes play, on voices 0 and 1");
      Rig<4> r;
      CHECK_EQUAL(r.vf->getVoiceLimit(), 4);
      r.vf->setVoiceLimit(2);
      CHECK_EQUAL(r.vf->getVoiceLimit(), 2);
      const int notes[4] = { 60, 64, 67, 71 };
      for(int k=0; k<4; ++k){
	r.send(MidiMessage::note(0, notes[k], 100));
	r.run(4); // past the steal fade
      }
      CHECK_EQUAL(r.held(), 2);
      CHECK(r.find(keyHz(60)) < 0);
      CHECK(r.find(keyHz(64)) < 0);
      int a = r.find(keyHz(67)), b = r.find(keyHz(71));
      CHECK(a >= 0 && a < 2 && b >= 0 && b < 2 && a != b);
      CHECK(!r.vf->isActive(2) && !r.vf->isActive(3));
      CHECK_EQUAL(r.voice[2].resets + r.voice[3].resets, 0);
      CHECK_CLOSE(r.out[0], 2.0f, 1e-6);
      // clamped to 1..VOICES
      r.vf->setVoiceLimit(9);
      CHECK_EQUAL(r.vf->getVoiceLimit(), 4);
      r.vf->setVoiceLimit(0);
      CHECK_EQUAL(r.vf->getVoiceLimit(), 1);
    }
    {
      TEST("voice limit raised: new notes take the freed voices without a steal");
      Rig<4> r;
      r.vf->setVoiceLimit(2);
      r.send(MidiMessage::note(0, 60, 100));
      r.send(MidiMessage::note(0, 64, 100));
      r.run();
      r.vf->setVoiceLimit(4);
      r.send(MidiMessage::note(0, 67, 100));
      r.send(MidiMessage::note(0, 71, 100));
      bool fading = false;
      for(int i=0; i<4; ++i)
	fading |= r.vf->getSlot(i).state == Rig<4>::Framework::Slot::FADING;
      CHECK(!fading);
      r.run();
      CHECK_EQUAL(r.held(), 4);
      int c = r.find(keyHz(67)), d = r.find(keyHz(71));
      CHECK(c >= 2 && d >= 2 && c != d);
      CHECK(r.find(keyHz(60)) >= 0 && r.find(keyHz(64)) >= 0);
      CHECK_CLOSE(r.out[0], 4.0f, 1e-6);
    }
    {
      TEST("voice limit dropped: the voices past it fade out with the steal fade, no click");
      Rig<4> r;
      const int FADE = r.vf->getFadeLength();
      for(int k=0; k<4; ++k)
	r.send(MidiMessage::note(0, 60 + 2*k, 100));
      r.run(4); // every note past the fade length: their fades start at once
      CHECK_CLOSE(r.out[0], 4.0f, 1e-6);
      float last = r.out[Rig<4>::BLOCK-1];
      r.vf->setVoiceLimit(2);
      CHECK_EQUAL(r.held(), 2);
      float step = 0;
      for(int b=0; b<6; ++b){
	r.run();
	for(int k=0; k<Rig<4>::BLOCK; ++k){
	  step = fmaxf(step, fabsf(r.out[k] - last));
	  last = r.out[k];
	}
      }
      // two raised-cosine fades together: at most 2 sin(pi/(2 FADE)) a sample
      CHECK(step > 0);
      CHECK(step <= 2*sinf(M_PI/(2*FADE)) + 1e-5f);
      CHECK_CLOSE(r.out[0], 2.0f, 1e-6);
      CHECK(!r.vf->isActive(2) && !r.vf->isActive(3));
      CHECK(!r.voice[2].gated && !r.voice[3].gated);
      CHECK(r.vf->isActive(0) && r.vf->isActive(1));
      CHECK(r.voice[0].gated && r.voice[1].gated);
      // the retired notes' note-offs change nothing; the kept ones still end
      r.send(MidiMessage::note(0, 64, 0));
      r.send(MidiMessage::note(0, 66, 0));
      CHECK_EQUAL(r.held(), 2);
      r.send(MidiMessage::note(0, 60, 0));
      r.send(MidiMessage::note(0, 62, 0));
      CHECK_EQUAL(r.held(), 0);
      // and new notes stay within the limit
      r.vf->setRingTime(0);
      r.run();
      r.send(MidiMessage::note(0, 72, 100));
      r.send(MidiMessage::note(0, 74, 100));
      r.send(MidiMessage::note(0, 76, 100));
      r.run(4);
      CHECK(!r.vf->isActive(2) && !r.vf->isActive(3));
      CHECK_EQUAL(r.held(), 2);
    }
    {
      TEST("voice limit dropped during a steal's fade: the voice fades to silence, then is free");
      Rig<4> r;
      for(int k=0; k<4; ++k)
	r.send(MidiMessage::note(0, 60 + 2*k, 100));
      r.run(4);
      r.send(MidiMessage::note(0, 72, 100)); // steals voice 0's 60
      r.vf->setVoiceLimit(4);
      r.send(MidiMessage::note(0, 74, 100)); // steals voice 1's 62
      CHECK(r.vf->getSlot(1).state == Rig<4>::Framework::Slot::FADING);
      r.vf->setVoiceLimit(1);
      r.run(4);
      CHECK(!r.vf->isActive(1) && !r.vf->isActive(2) && !r.vf->isActive(3));
      CHECK_EQUAL(r.voice[1].resets, 1); // 74 never started
      CHECK_CLOSE(r.voice[0].frequency, keyHz(72), 0.01);
      CHECK_EQUAL(r.held(), 1);
      // raised mid-fade, a retiring voice given a note starts it at the fade's end
      r.vf->setVoiceLimit(2);
      r.send(MidiMessage::note(0, 76, 100));
      r.vf->setVoiceLimit(1);
      r.vf->setVoiceLimit(2);
      r.send(MidiMessage::note(0, 77, 100));
      r.run(6); // 76 sounds the fade length, then fades
      CHECK_EQUAL(r.held(), 2);
      CHECK(r.find(keyHz(77)) >= 0 && r.find(keyHz(77)) < 2);
    }
    {
      TEST("voice limit with MPE: per-note bend, pressure and slide stay with their notes");
      Rig<4> r;
      r.mpeZone();
      r.vf->setSmoothingTime(0);
      r.vf->setVoiceLimit(2);
      for(int k=0; k<4; ++k){
	r.send(MidiMessage::note(1+k, 60 + 4*k, 100)); // channels 2 to 5
	r.run(4);
      }
      int a = r.find(keyHz(68)), b = r.find(keyHz(72)); // channels 4 and 5
      CHECK(a >= 0 && a < 2 && b >= 0 && b < 2 && a != b);
      if(a >= 0 && b >= 0){
	// a stolen note's channel reaches no voice
	r.send(MidiMessage::pb(1, 2048));
	r.send(MidiMessage::cp(1, 127));
	r.run();
	CHECK_CLOSE(r.voice[a].frequency, keyHz(68), 0.01);
	CHECK_CLOSE(r.voice[b].frequency, keyHz(72), 0.01);
	CHECK_EQUAL(r.voice[a].pressure + r.voice[b].pressure, 0);
	r.send(MidiMessage::pb(3, 2048)); // channel 4, +12
	r.send(MidiMessage::cp(3, 64));
	r.send(MidiMessage::cc(3, MIDI_CC_FREQ_CUTOFF, 127));
	r.run();
	CHECK_CLOSE(r.voice[a].frequency, keyHz(80), 0.01);
	CHECK_CLOSE(r.voice[a].pressure, 0.5f, 1e-6);
	CHECK_CLOSE(r.voice[a].modulation, 1.0f, 1e-6);
	CHECK_CLOSE(r.voice[b].frequency, keyHz(72), 0.01);
	// raised: a new note on a free voice takes its own channel's values
	r.vf->setVoiceLimit(4);
	r.send(MidiMessage::pb(5, 2048)); // channel 6
	r.send(MidiMessage::note(5, 50, 100));
	r.run();
	int c = r.find(keyHz(62));
	CHECK(c >= 2);
	CHECK_CLOSE(r.voice[a].frequency, keyHz(80), 0.01);
	// dropped to 2: c fades with the controls it had; a and b keep their channels
	r.vf->setVoiceLimit(2);
	r.send(MidiMessage::pb(5, 0));
	r.send(MidiMessage::pb(4, -8192)); // channel 5, -48
	r.run();
	if(c >= 0){
	  CHECK_CLOSE(r.voice[c].frequency, keyHz(62), 0.01);
	}
	CHECK_CLOSE(r.voice[b].frequency, keyHz(24), 0.01);
	CHECK_CLOSE(r.voice[a].frequency, keyHz(80), 0.01);
	r.run(4);
	CHECK(!r.vf->isActive(2) && !r.vf->isActive(3));
	// the zone's bend still reaches the kept notes
	r.send(MidiMessage::pb(0, 8191));
	r.run();
	CHECK_CLOSE(r.voice[a].frequency, keyHz(80 + 2*8191/8192.0f), 0.01);
      }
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
    {
      TEST(".cfg record bytes: the Witch's parameter and CC records, the settings' framing");
      // parameter B (1) at 0.5: 0x1000 = 4096 = 0.5 x 8192, high byte first
      const uint8_t bytes[] = {0xb0, 1, 0x10, 0x00,
			       0x0b, 0xb0, 7, 100,                     // CC 7 = 100, channel 1
			       VOICE_CFG_SETTING, VOICE_SET_GLIDE_TIME, 0x01, 0xf4}; // 500 ms
      VoiceCfgRecord r;
      memcpy(r.data, bytes, 4);
      CHECK(r.isParameter());
      CHECK(!r.isMidi());
      CHECK_EQUAL(r.getId(), 1);
      CHECK_EQUAL(r.getFixed(), 0.5f);
      memcpy(r.data, bytes + 4, 4);
      CHECK(r.isMidi());
      CHECK(!r.isParameter());
      CHECK(r.getMidiMessage().isControlChange());
      CHECK_EQUAL(r.getMidiMessage().getControllerValue(), 100);
      memcpy(r.data, bytes + 8, 4);
      CHECK(!r.isMidi());
      CHECK_EQUAL(r.getWord(), 500);
      // the writers make the same bytes
      VoiceCfgRecord w = VoiceCfgRecord::parameter(1, 0.5f);
      CHECK(memcmp(w.data, bytes, 4) == 0);
      w = VoiceCfgRecord::midi(MidiMessage::cc(0, 7, 100));
      CHECK(memcmp(w.data, bytes + 4, 4) == 0);
      w = VoiceCfgRecord::setting(VOICE_SET_GLIDE_TIME, 500);
      CHECK(memcmp(w.data, bytes + 8, 4) == 0);
      // negative fixed values round trip, and clamp at the int16 range
      CHECK_CLOSE(VoiceCfgRecord::depth(1, 2, -0.3f).getFixed(), -0.3f, 1/8192.0f);
      CHECK_CLOSE(VoiceCfgRecord::parameter(0, 9).getFixed(), 32767/8192.0f, 1e-6);
      CHECK_EQUAL(VoiceCfgRecord::parameter(0, -9).getFixed(), -4);
    }
    {
      TEST(".cfg settings load into the framework and the macros");
      typedef Rig<2>::Framework Framework;
      typedef VoiceMacros<2, 3> Macros;
      Rig<2> r;
      Macros* vm = Macros::create(48000);
      ParamResponse* p[3];
      for(int i=0; i<3; ++i){
	p[i] = ParamResponse::create(PARAM_SNAP, 0, 1, 0, 48000);
	vm->add(p[i]);
      }
      VoiceCfgRecord cfg[] = {
	VoiceCfgRecord::setting(VOICE_SET_MODE, VOICE_LEGATO),
	VoiceCfgRecord::setting(VOICE_SET_GLIDE, GLIDE_LEGATO),
	VoiceCfgRecord::setting(VOICE_SET_GLIDE_TIME, 250),
	VoiceCfgRecord::setting(VOICE_SET_PORTAMENTO, 0),
	VoiceCfgRecord::setting(VOICE_SET_VELOCITY_CURVE, VELOCITY_LINEAR),
	VoiceCfgRecord::setting(VOICE_SET_VELOCITY_RANGE, 3650),
	VoiceCfgRecord::setting(VOICE_SET_ZONE_BEND_RANGE, 1200),
	VoiceCfgRecord::setting(VOICE_SET_NOTE_BEND_RANGE, 2400),
	VoiceCfgRecord::setting(VOICE_SET_MPE, 0),
	VoiceCfgRecord::setting(VOICE_SET_FADE_TIME, 500),
	VoiceCfgRecord::setting(VOICE_SET_RING_TIME, 1500),
	VoiceCfgRecord::setting(VOICE_SET_SMOOTHING_TIME, 1000),
	VoiceCfgRecord::setting(VOICE_SET_SLIDE_DEFAULT, 0),
	VoiceCfgRecord::depth(1, 2, -0.5f),
	VoiceCfgRecord::snapshot(1, 0, 0.75f),
	VoiceCfgRecord::macro(0, 0.25f),
	VoiceCfgRecord::morph(0.5f),
	VoiceCfgRecord::parameter(PARAMETER_C, 0.125f),
	VoiceCfgRecord::midi(MidiMessage::cc(0, MIDI_CC_SUSTAIN, 127)),
      };
      // with a trailing part record, which is ignored
      uint8_t image[sizeof(cfg) + 2];
      memcpy(image, cfg, sizeof(cfg));
      image[sizeof(cfg)] = VOICE_CFG_SETTING;
      image[sizeof(cfg) + 1] = VOICE_SET_MODE;
      CfgTarget<Framework, Macros> t(r.vf, vm);
      CHECK_EQUAL(applyVoiceCfg(t, image + 0, sizeof(image)), sizeof(cfg)/4);
      CHECK_EQUAL(r.vf->getMode(), VOICE_LEGATO);
      CHECK_EQUAL(r.vf->getGlide(), GLIDE_LEGATO);
      CHECK_CLOSE(r.vf->getGlideTime(), 0.25f, 1e-6);
      CHECK(!r.vf->isPortamento());
      CHECK_EQUAL(r.vf->getVelocityMap().getCurve(), VELOCITY_LINEAR);
      CHECK_CLOSE(r.vf->getVelocityMap().getDynamicRange(), 36.5f, 1e-4);
      CHECK_CLOSE(r.vf->getZoneBendRange(), 12, 1e-4);
      CHECK_CLOSE(r.vf->getNoteBendRange(), 24, 1e-4);
      CHECK(!r.vf->isMpe());
      CHECK_EQUAL(r.vf->getFadeLength(), 240); // 5 ms at 48 kHz
      CHECK_EQUAL(r.vf->getRingSamples(), 72000);
      CHECK_CLOSE(r.vf->getSmoothingTime(), 0.01f, 1e-6);
      CHECK_EQUAL(r.vf->getSlideDefault(), 0);
      CHECK_EQUAL(vm->getDepth(1, 2), -0.5f);
      CHECK_EQUAL(vm->getSnapshot(1, 0), 0.75f);
      CHECK_EQUAL(vm->getMacroValue(0), 0.25f);
      CHECK_EQUAL(vm->getMorph(), 0.5f);
      // the patch's own records reach it
      CHECK_EQUAL(t.params, 1);
      CHECK_EQUAL(t.param[PARAMETER_C], 0.125f);
      CHECK_EQUAL(t.midi, 1);
      // and the settings act: omni, the zone's 12 semitone bend, sustain held
      r.vf->setSmoothingTime(0);
      r.send(MidiMessage::note(5, 60, 100));
      r.send(MidiMessage::pb(5, 8191));
      r.run();
      CHECK(r.find(keyHz(72 - 12/8192.0f)) >= 0);
      r.send(MidiMessage::note(5, 60, 0));
      CHECK(r.voice[0].gated);
      Macros::destroy(vm);
      for(int i=0; i<3; ++i)
	ParamResponse::destroy(p[i]);
    }
    {
      TEST(".cfg: out of range settings and indices, and unknown tags, are skipped");
      typedef Rig<1>::Framework Framework;
      typedef VoiceMacros<2, 3> Macros;
      Rig<1> r;
      Macros* vm = Macros::create(48000);
      VoiceCfgRecord cfg[] = {
	VoiceCfgRecord::setting(VOICE_SET_MODE, 7),
	VoiceCfgRecord::setting(VOICE_SET_VELOCITY_CURVE, 9),
	VoiceCfgRecord::setting(VOICE_SET_SLIDE_DEFAULT, 200),
	VoiceCfgRecord::make(VOICE_CFG_SETTING, 99, 1),
	VoiceCfgRecord::depth(3, 0, 1),
	VoiceCfgRecord::snapshot(0, 5, 1),
	VoiceCfgRecord::macro(2, 1),
	VoiceCfgRecord::make(0x40, 1, 2),
      };
      CfgTarget<Framework, Macros> t(r.vf, vm);
      CHECK_EQUAL(applyVoiceCfg(t, cfg, sizeof(cfg)), 8);
      CHECK_EQUAL(r.vf->getMode(), VOICE_POLY);
      CHECK_EQUAL(r.vf->getVelocityMap().getCurve(), VELOCITY_DLS);
      CHECK_CLOSE(r.vf->getSlideDefault(), 64/127.0f, 1e-7);
      CHECK_EQUAL(t.params + t.midi, 0);
      CHECK_EQUAL(vm->getMacroValue(0) + vm->getMacroValue(1), 0);
      Macros::destroy(vm);
    }
    {
      TEST("CC echo: a knob change goes out as CC, once per step, with hysteresis");
      EchoMockPatch patch;
      VoiceCcEcho<2> echo;
      CHECK_EQUAL(echo.map(PARAMETER_A, 20), 0);
      CHECK_EQUAL(echo.map(PARAMETER_B, 21, 3), 1);
      CHECK_EQUAL(echo.map(PARAMETER_C, 22), 2); // full
      patch.knob(PARAMETER_A, 0.5f);
      // the first block sends every value, as the Witch's restore()
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 2);
      CHECK_EQUAL(patch.sent[0].getControllerNumber(), 20);
      CHECK_EQUAL(patch.sent[0].getControllerValue(), 64);
      CHECK_EQUAL(patch.sent[1].getChannel(), 3);
      CHECK_EQUAL(patch.sent[1].getControllerValue(), 0);
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 2);
      // jitter about the step edge (63.5) stays quiet
      patch.knob(PARAMETER_A, 63.3f/127);
      echo.process(&patch);
      patch.knob(PARAMETER_A, 64.7f/127);
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 2);
      // a real move goes out
      patch.knob(PARAMETER_A, 100/127.0f);
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 3);
      CHECK_EQUAL(patch.sent[2].getControllerValue(), 100);
      CHECK(patch.sent[2].isControlChange());
    }
    {
      TEST("CC echo: a received CC sets its parameter and is not sent back");
      EchoMockPatch patch;
      VoiceCcEcho<2> echo;
      echo.map(PARAMETER_A, 20);
      echo.map(PARAMETER_B, 21);
      patch.knob(PARAMETER_A, 0.2f);
      echo.process(&patch);
      patch.count = 0;
      // not mapped: left to the patch
      CHECK(!echo.processMidi(&patch, MidiMessage::cc(0, 30, 5)));
      CHECK(!echo.processMidi(&patch, MidiMessage::cc(1, 20, 5)));
      CHECK(!echo.processMidi(&patch, MidiMessage::note(0, 20, 5)));
      for(int v=0; v<128; v+=9){
	CHECK(echo.processMidi(&patch, MidiMessage::cc(0, 20, v)));
	CHECK_CLOSE(patch.getParameterValue(PARAMETER_A), v/127.0f, 1/4096.0f);
	echo.process(&patch);
      }
      CHECK_EQUAL(patch.count, 0);
      // then the knob moves: it is echoed
      patch.knob(PARAMETER_A, 0.9f);
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 1);
      CHECK_EQUAL(patch.sent[0].getControllerValue(), 114);
    }
    {
      TEST("CC echo: a reading that lags a received CC waits, then goes out if it never arrives");
      EchoMockPatch patch;
      VoiceCcEcho<1> echo;
      echo.map(PARAMETER_A, 20);
      echo.setHoldBlocks(2);
      patch.knob(PARAMETER_A, 0.2f);
      echo.process(&patch);
      patch.count = 0;
      // the device reports the CC's value a block late: no echo of 0.2
      echo.received(0, 100);
      echo.process(&patch);
      patch.knob(PARAMETER_A, 100/127.0f);
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 0);
      // a reading that never takes the CC's value: sent after the hold
      echo.received(0, 10);
      echo.process(&patch);
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 0);
      echo.process(&patch);
      CHECK_EQUAL(patch.count, 1);
      CHECK_EQUAL(patch.sent[0].getControllerValue(), 100);
    }
  }
};
