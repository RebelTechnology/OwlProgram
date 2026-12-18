#include "TestPatch.hpp"
#include <algorithm>
#include <new>
#include <string.h>
#include "AbstractSynth.h"
#include "PolyphonicProcessor.h"
#include "MidiPolyphonicExpressionProcessor.h"

/*
 * Unit tests for MIDI voice allocation: MidiPolyphonicExpressionProcessor (MPE
 * Lower and Upper Zone, voices allocated by note, note level bend, CC74 and
 * pressure on the note's voice), PolyphonicProcessor (voice stealing), RPN
 * parsing in VoiceAllocator and the voice-summing signal processor wrappers.
 * Channels in the comments are 1-based, as in the MPE specification; the
 * message constructors take 0-based channels.
 */
class MockVoice : public AbstractSynth {
public:
  bool gated = false;
  float frequency = 0;
  float modulation = 0;
  float pressure = 0;
  // blocks whose input and output sizes differ
  int mismatched = 0;
  // samples generated so far
  int generated = 0;
  void setFrequency(float freq){ frequency = freq; }
  void setGain(float gain){}
  void gate(bool state){ gated = state; }
  void trigger(){}
  void setModulation(float value){ modulation = value; }
  void setPressure(float value){ pressure = value; }
  using AbstractSynth::process;
  float process(float input){ return input + 1; }
  void process(FloatArray input, FloatArray output){
    if(input.getSize() != output.getSize())
      mismatched++;
    size_t size = std::min(input.getSize(), output.getSize());
    for(size_t i=0; i<size; ++i)
      output[i] = input[i] + 1;
  }
  void process(AudioBuffer& input, AudioBuffer& output){
    if(input.getSize() != output.getSize())
      mismatched++;
    for(int ch=0; ch<output.getChannels(); ++ch)
      process(input.getSamples(ch), output.getSamples(ch));
  }
  float generate(){ return ++generated; }
  void generate(FloatArray output){
    for(size_t i=0; i<output.getSize(); ++i)
      output[i] = ++generated;
  }
  void generate(AudioBuffer& output){
    int start = generated;
    for(int ch=0; ch<output.getChannels(); ++ch){
      generated = start;
      generate(output.getSamples(ch));
    }
  }
};

// Channels at arbitrary addresses, to alias some channels of another buffer
class ChannelBuffer : public AudioBuffer {
  FloatArray channels[2];
public:
  ChannelBuffer(FloatArray left, FloatArray right){
    channels[0] = left;
    channels[1] = right;
  }
  FloatArray getSamples(int channel){ return channels[channel]; }
  int getChannels(){ return 2; }
  int getSize(){ return channels[0].getSize(); }
  void clear(){
    channels[0].clear();
    channels[1].clear();
  }
};

template<class Allocator, int VOICES>
struct Voices {
  MockVoice voice[VOICES];
  void attach(Allocator& allocator){
    for(int i=0; i<VOICES; ++i)
      allocator.setVoice(i, &voice[i]);
  }
  int gated(){
    int n = 0;
    for(int i=0; i<VOICES; ++i)
      n += voice[i].gated;
    return n;
  }
  // the gated voice playing this note, or -1
  int find(uint8_t note){
    for(int i=0; i<VOICES; ++i)
      if(voice[i].gated && voice[i].getNote() == note)
	return i;
    return -1;
  }
};

// Exposes the input copy, to see whether a block reallocates it
template<class Processor>
struct CopyProbe : public Processor {
  template <typename Buffer>
  CopyProbe(Buffer buffer) : Processor(buffer) {}
  const void* copy(){ return this->input_copy.getData(); }
};
template<class Processor>
struct MultiCopyProbe : public Processor {
  MultiCopyProbe(AudioBuffer* buffer) : Processor(buffer) {}
  const void* copy(){ return this->input_copy; }
};

static float semitonesToHz(float note){
  return 440 * exp2f((note - 69) / 12);
}

static void sendRpn(MidiProcessor& p, uint8_t ch, uint16_t id, uint8_t msb){
  p.process(MidiMessage::cc(ch, MIDI_CC_RPN_MSB, id >> 7));
  p.process(MidiMessage::cc(ch, MIDI_CC_RPN_LSB, id & 0x7f));
  p.process(MidiMessage::cc(ch, MIDI_CC_DATAENTRY_MSB, msb));
}

class VoiceAllocatorTestPatch : public TestPatch {
public:
  typedef MidiPolyphonicExpressionProcessor<MockVoice, 4> Mpe;
  typedef PolyphonicProcessor<MockVoice, 4> Poly;
  VoiceAllocatorTestPatch(){
    {
      TEST("MPE notes on channels 2 and 6 sound on two voices");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      mpe.process(MidiMessage::note(1, 60, 100)); // C4 on channel 2
      mpe.process(MidiMessage::note(5, 64, 100)); // E4 on channel 6
      CHECK_EQUAL(v.gated(), 2);
      int c4 = v.find(60), e4 = v.find(64);
      CHECK(c4 >= 0);
      CHECK(e4 >= 0);
      CHECK(c4 != e4);
      if(c4 >= 0 && e4 >= 0){
	// full-up bend on channel 6 bends E4 only, by the default 48 semitones
	mpe.process(MidiMessage::pb(5, 8191));
	CHECK_CLOSE(v.voice[e4].getPitchBend(), 48*8191/8192.0f, 1e-4);
	CHECK_CLOSE(v.voice[c4].getPitchBend(), 0, 1e-6);
	CHECK_CLOSE(v.voice[c4].frequency, semitonesToHz(60), 0.01);
	// CC74 and pressure on channel 6 reach E4's voice only
	mpe.process(MidiMessage::cc(5, MIDI_CC_FREQ_CUTOFF, 127));
	mpe.process(MidiMessage::cp(5, 64));
	CHECK(v.voice[e4].modulation > 0);
	CHECK_CLOSE(v.voice[e4].pressure, 0.5, 1e-6);
	CHECK_EQUAL(v.voice[c4].modulation, 0);
	CHECK_EQUAL(v.voice[c4].pressure, 0);
	// note-off on channel 6 ends E4 and leaves C4 sounding
	mpe.process(MidiMessage::note(5, 64, 0));
	CHECK(!v.voice[e4].gated);
	CHECK(v.voice[c4].gated);
	// the bend still follows E4's voice in its release
	mpe.process(MidiMessage::pb(5, 0));
	CHECK_CLOSE(v.voice[e4].getPitchBend(), 0, 1e-6);
      }
    }
    {
      TEST("MPE allocates by note across all member channels");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      // channels 2, 6, 10 and 14 all map to one voice by channel modulo voices
      for(int i=0; i<4; ++i)
	mpe.process(MidiMessage::note(1+4*i, 60+i, 100));
      CHECK_EQUAL(v.gated(), 4);
      for(int i=0; i<4; ++i)
	CHECK(v.find(60+i) >= 0);
      // a note-off on a channel with no note leaves every voice sounding
      mpe.process(MidiMessage::note(2, 60, 0));
      CHECK_EQUAL(v.gated(), 4);
    }
    {
      TEST("MPE steals the oldest held voice");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      for(int i=0; i<4; ++i)
	mpe.process(MidiMessage::note(1+i, 60+i, 100));
      // replace the first note, so that the oldest held note is the second
      mpe.process(MidiMessage::note(1, 60, 0));
      mpe.process(MidiMessage::note(6, 64, 100));
      int oldest = v.find(61);
      mpe.process(MidiMessage::note(7, 70, 100));
      CHECK_EQUAL(v.find(70), oldest);
      CHECK_EQUAL(v.find(61), -1);
      CHECK(v.find(62) >= 0 && v.find(63) >= 0 && v.find(64) >= 0);
      // the stolen note's channel no longer reaches the voice
      mpe.process(MidiMessage::pb(2, 8191));
      CHECK_CLOSE(v.voice[oldest].getPitchBend(), 0, 1e-6);
    }
    {
      TEST("MPE takes the voice released longest ago");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      for(int i=0; i<4; ++i)
	mpe.process(MidiMessage::note(1+i, 60+i, 100));
      int first = v.find(62), second = v.find(60);
      mpe.process(MidiMessage::note(3, 62, 0));
      mpe.process(MidiMessage::note(1, 60, 0));
      mpe.process(MidiMessage::note(5, 70, 100));
      CHECK_EQUAL(v.find(70), first);
      mpe.process(MidiMessage::note(6, 71, 100));
      CHECK_EQUAL(v.find(71), second);
    }
    {
      TEST("MPE Configuration Message selects the Upper Zone, master channel 16");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      CHECK_EQUAL(mpe.getMasterChannel(), 1);
      sendRpn(mpe, 15, MIDI_RPN_MPE_CONFIGURATION, 15);
      CHECK_EQUAL(mpe.getMasterChannel(), 16);
      CHECK(mpe.isMasterChannel(MidiMessage::note(15, 60, 100)));
      CHECK(!mpe.isMasterChannel(MidiMessage::note(0, 60, 100)));
      // channel 15 is a member channel, on a valid voice
      mpe.process(MidiMessage::note(14, 60, 100));
      int idx = v.find(60);
      CHECK(idx >= 0 && idx < 4);
      // a zone bend on channel 16 reaches every voice
      mpe.process(MidiMessage::pb(15, 8191));
      CHECK_CLOSE(v.voice[idx].getPitchBend(), 2*8191/8192.0f, 1e-4);
      // a Lower Zone MCM on channel 1 goes back to master channel 1
      sendRpn(mpe, 0, MIDI_RPN_MPE_CONFIGURATION, 15);
      CHECK_EQUAL(mpe.getMasterChannel(), 1);
      // an MCM on any other channel is ignored
      sendRpn(mpe, 4, MIDI_RPN_MPE_CONFIGURATION, 15);
      CHECK_EQUAL(mpe.getMasterChannel(), 1);
    }
    {
      TEST("MPE member channel RPN 0 sets the note bend range only");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      sendRpn(mpe, 2, MIDI_RPN_PITCH_BEND_RANGE, 24);
      CHECK_CLOSE(mpe.getNotePitchBendRange(), 24, 1e-6);
      CHECK_CLOSE(mpe.getPitchBendRange()*8192, 2, 1e-6);
      mpe.process(MidiMessage::note(2, 60, 100));
      mpe.process(MidiMessage::pb(2, -8192));
      CHECK_CLOSE(v.voice[v.find(60)].getPitchBend(), -24, 1e-4);
      // on the master channel it sets the zone range
      sendRpn(mpe, 0, MIDI_RPN_PITCH_BEND_RANGE, 12);
      CHECK_CLOSE(mpe.getPitchBendRange()*8192, 12, 1e-4);
      CHECK_CLOSE(mpe.getNotePitchBendRange(), 24, 1e-6);
      // an MCM restores the default ranges
      sendRpn(mpe, 0, MIDI_RPN_MPE_CONFIGURATION, 15);
      CHECK_CLOSE(mpe.getNotePitchBendRange(), 48, 1e-6);
      CHECK_CLOSE(mpe.getPitchBendRange()*8192, 2, 1e-4);
    }
    {
      TEST("MPE zone pitch bend uses the bend range once");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      mpe.process(MidiMessage::note(0, 69, 100)); // A4 on master channel 1
      mpe.process(MidiMessage::pb(0, 8191));
      int idx = v.find(69);
      CHECK(idx >= 0);
      if(idx >= 0){
	CHECK_CLOSE(v.voice[idx].getPitchBend(), 2*8191/8192.0f, 1e-4);
	CHECK_CLOSE(v.voice[idx].frequency, semitonesToHz(69 + 2*8191/8192.0f), 0.01);
      }
      // zone and note bends add
      mpe.process(MidiMessage::pb(1, 0)); // channel 2 bend, before its note
      mpe.process(MidiMessage::pb(1, 4096));
      mpe.process(MidiMessage::note(1, 60, 100));
      int note = v.find(60);
      CHECK(note >= 0);
      if(note >= 0)
	CHECK_CLOSE(v.voice[note].getPitchBend(), 2*8191/8192.0f + 24, 1e-3);
      mpe.process(MidiMessage::pb(0, 0));
      if(note >= 0)
	CHECK_CLOSE(v.voice[note].getPitchBend(), 24, 1e-3);
    }
    {
      TEST("MPE master channel notes allocate and release by note");
      Mpe mpe;
      Voices<Mpe, 4> v;
      v.attach(mpe);
      mpe.process(MidiMessage::note(0, 60, 100));
      mpe.process(MidiMessage::note(0, 64, 100));
      CHECK_EQUAL(v.gated(), 2);
      mpe.process(MidiMessage::note(0, 60, 0));
      CHECK_EQUAL(v.find(60), -1);
      CHECK(v.find(64) >= 0);
    }
    {
      TEST("MPE state initialised");
      alignas(Mpe) unsigned char memory[sizeof(Mpe)];
      memset(memory, 0xff, sizeof(memory));
      Mpe* mpe = new(memory) Mpe();
      Voices<Mpe, 4> v;
      v.attach(*mpe);
      for(int i=0; i<4; ++i){
	mpe->process(MidiMessage::note(1+i, 60+i, 100));
	CHECK_EQUAL(v.find(60+i), i);
	CHECK_EQUAL(v.voice[i].modulation, 0);
	CHECK_EQUAL(v.voice[i].pressure, 0);
	CHECK_EQUAL(v.voice[i].getPitchBend(), 0);
      }
      mpe->~Mpe();
    }
    {
      TEST("Polyphonic steals the oldest held voice");
      Poly poly;
      Voices<Poly, 4> v;
      v.attach(poly);
      const uint8_t notes[] = {60, 61, 62, 63, 70, 71, 72};
      for(int i=0; i<7; ++i)
	poly.process(MidiMessage::note(0, notes[i], 100));
      CHECK_EQUAL(v.gated(), 4);
      CHECK_EQUAL(poly.getNumberOfTakenVoices(), 4);
      CHECK(v.find(63) >= 0);
      CHECK(v.find(70) >= 0);
      CHECK(v.find(71) >= 0);
      CHECK(v.find(72) >= 0);
    }
    {
      TEST("Polyphonic takes the voice released longest ago");
      Poly poly;
      Voices<Poly, 4> v;
      v.attach(poly);
      for(int i=0; i<4; ++i)
	poly.process(MidiMessage::note(0, 60+i, 100));
      int first = v.find(62), second = v.find(60);
      poly.process(MidiMessage::note(0, 62, 0));
      poly.process(MidiMessage::note(0, 60, 0));
      // a repeated note-off does not move the voice to the back
      poly.process(MidiMessage::note(0, 62, 0));
      poly.process(MidiMessage::note(0, 70, 100));
      CHECK_EQUAL(v.find(70), first);
      poly.process(MidiMessage::note(0, 71, 100));
      CHECK_EQUAL(v.find(71), second);
    }
    {
      TEST("Polyphonic state initialised");
      alignas(Poly) unsigned char memory[sizeof(Poly)];
      memset(memory, 0xff, sizeof(memory));
      Poly* poly = new(memory) Poly();
      Voices<Poly, 4> v;
      v.attach(*poly);
      CHECK_EQUAL(poly->getNumberOfTakenVoices(), 0);
      poly->process(MidiMessage::note(0, 60, 100));
      CHECK_EQUAL(v.find(60), 0);
      CHECK_EQUAL(poly->getNumberOfTakenVoices(), 1);
      poly->~Poly();
    }
    {
      TEST("RPN number MSB and LSB in either order");
      Poly poly;
      Voices<Poly, 4> v;
      v.attach(poly);
      // MSB first, LSB first: RPN 0, pitch bend range
      sendRpn(poly, 0, MIDI_RPN_PITCH_BEND_RANGE, 12);
      CHECK_CLOSE(poly.getPitchBendRange()*8192, 12, 1e-4);
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_LSB, 0));
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_MSB, 0));
      poly.process(MidiMessage::cc(0, MIDI_CC_DATAENTRY_MSB, 7));
      CHECK_CLOSE(poly.getPitchBendRange()*8192, 7, 1e-4);
      // RPN 0x0080 (MSB 1, LSB 0) is not the bend range, in either order
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_MSB, 1));
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_LSB, 0));
      poly.process(MidiMessage::cc(0, MIDI_CC_DATAENTRY_MSB, 3));
      CHECK_CLOSE(poly.getPitchBendRange()*8192, 7, 1e-4);
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_LSB, 0));
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_MSB, 1));
      poly.process(MidiMessage::cc(0, MIDI_CC_DATAENTRY_MSB, 3));
      CHECK_CLOSE(poly.getPitchBendRange()*8192, 7, 1e-4);
      // after the null RPN, MSB first, data entry is ignored
      sendRpn(poly, 0, MIDI_RPN_PITCH_BEND_RANGE, 5);
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_MSB, 127));
      poly.process(MidiMessage::cc(0, MIDI_CC_RPN_LSB, 127));
      poly.process(MidiMessage::cc(0, MIDI_CC_DATAENTRY_MSB, 9));
      CHECK_CLOSE(poly.getPitchBendRange()*8192, 5, 1e-4);
      // NRPN data entry does not land on the last RPN
      sendRpn(poly, 0, MIDI_RPN_PITCH_BEND_RANGE, 5);
      poly.process(MidiMessage::cc(0, MIDI_CC_NRPN_MSB, 0));
      poly.process(MidiMessage::cc(0, MIDI_CC_NRPN_LSB, 0));
      poly.process(MidiMessage::cc(0, MIDI_CC_DATAENTRY_MSB, 9));
      CHECK_CLOSE(poly.getPitchBendRange()*8192, 5, 1e-4);
    }
    {
      TEST("signal processor sums each voice's output once");
      typedef VoiceAllocatorSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      Processor* p = Processor::create(16);
      MockVoice voices[2];
      p->setVoice(0, &voices[0]);
      p->setVoice(1, &voices[1]);
      FloatArray input = FloatArray::create(16);
      FloatArray output = FloatArray::create(16);
      // out of place, with output not cleared: 2 * (0.5 + 1)
      input.setAll(0.5);
      output.setAll(7);
      p->process(input, output);
      CHECK_CLOSE(output[0], 3, 1e-6);
      CHECK_CLOSE(output[15], 3, 1e-6);
      CHECK_CLOSE(input[0], 0.5, 1e-6);
      // in place
      p->process(input, input);
      CHECK_CLOSE(input[0], 3, 1e-6);
      CHECK_CLOSE(input[15], 3, 1e-6);
      CHECK_CLOSE(p->process(0.5f), 3, 1e-6);
      FloatArray::destroy(input);
      FloatArray::destroy(output);
      Processor::destroy(p);
    }
    {
      TEST("multi signal processor sums each voice's output once");
      typedef VoiceAllocatorMultiSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      Processor* p = Processor::create(2, 16);
      MockVoice voices[2];
      p->setVoice(0, &voices[0]);
      p->setVoice(1, &voices[1]);
      AudioBuffer* input = AudioBuffer::create(2, 16);
      AudioBuffer* output = AudioBuffer::create(2, 16);
      input->clear();
      input->add(0.5);
      output->clear();
      output->add(7);
      p->process(*input, *output);
      CHECK_CLOSE(output->getSamples(0)[0], 3, 1e-6);
      CHECK_CLOSE(output->getSamples(1)[15], 3, 1e-6);
      p->process(*input, *input);
      CHECK_CLOSE(input->getSamples(0)[0], 3, 1e-6);
      CHECK_CLOSE(input->getSamples(1)[15], 3, 1e-6);
      AudioBuffer::destroy(input);
      AudioBuffer::destroy(output);
      Processor::destroy(p);
    }
    {
      TEST("processors built without create() process in place");
      typedef VoiceAllocatorSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      typedef VoiceAllocatorMultiSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> MultiProcessor;
      MockVoice voices[2];
      FloatArray scratch = FloatArray::create(16);
      Processor* p = new Processor(scratch);
      p->setVoice(0, &voices[0]);
      p->setVoice(1, &voices[1]);
      FloatArray samples = FloatArray::create(16);
      samples.setAll(0.5);
      p->process(samples, samples);
      CHECK_CLOSE(samples[0], 3, 1e-6);
      CHECK_CLOSE(samples[15], 3, 1e-6);
      delete p;
      FloatArray::destroy(samples);
      FloatArray::destroy(scratch);
      AudioBuffer* multiScratch = AudioBuffer::create(2, 16);
      MultiProcessor* m = new MultiProcessor(multiScratch);
      m->setVoice(0, &voices[0]);
      m->setVoice(1, &voices[1]);
      AudioBuffer* buffer = AudioBuffer::create(2, 16);
      buffer->clear();
      buffer->add(0.5);
      m->process(*buffer, *buffer);
      CHECK_CLOSE(buffer->getSamples(0)[0], 3, 1e-6);
      CHECK_CLOSE(buffer->getSamples(1)[15], 3, 1e-6);
      delete m;
      AudioBuffer::destroy(buffer);
      AudioBuffer::destroy(multiScratch);
    }
    {
      TEST("multi signal processor in place on any channel");
      typedef VoiceAllocatorMultiSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      Processor* p = Processor::create(2, 16);
      MockVoice voices[2];
      p->setVoice(0, &voices[0]);
      p->setVoice(1, &voices[1]);
      FloatArray a = FloatArray::create(16);
      FloatArray b = FloatArray::create(16);
      FloatArray c = FloatArray::create(16);
      // only the right channel shared
      a.setAll(0.5);
      b.setAll(0.5);
      c.setAll(7);
      ChannelBuffer input(a, b);
      ChannelBuffer output(c, b);
      p->process(input, output);
      CHECK_CLOSE(c[0], 3, 1e-6);
      CHECK_CLOSE(b[0], 3, 1e-6);
      CHECK_CLOSE(b[15], 3, 1e-6);
      CHECK_CLOSE(a[0], 0.5, 1e-6);
      // input right channel is output left channel
      a.setAll(0.5);
      b.setAll(2.5);
      c.setAll(9);
      ChannelBuffer crossed(b, c);
      p->process(input, crossed);
      CHECK_CLOSE(b[0], 3, 1e-6);
      CHECK_CLOSE(c[0], 7, 1e-6);
      CHECK_CLOSE(c[15], 7, 1e-6);
      FloatArray::destroy(a);
      FloatArray::destroy(b);
      FloatArray::destroy(c);
      Processor::destroy(p);
    }
    {
      TEST("signal processor in place on overlapping arrays");
      typedef VoiceAllocatorSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      Processor* p = Processor::create(16);
      MockVoice voices[2];
      p->setVoice(0, &voices[0]);
      p->setVoice(1, &voices[1]);
      FloatArray samples = FloatArray::create(20);
      for(size_t i=0; i<samples.getSize(); ++i)
	samples[i] = i;
      // output starts 4 samples into the input
      p->process(samples.subArray(0, 16), samples.subArray(4, 16));
      for(size_t i=0; i<16; ++i)
	CHECK_CLOSE(samples[i+4], 2*(i+1.0f), 1e-6);
      FloatArray::destroy(samples);
      Processor::destroy(p);
    }
    {
      TEST("signal processor and generator with a block smaller than create()'s");
      typedef VoiceAllocatorSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      typedef VoiceAllocatorSignalGenerator<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Generator;
      Processor* p = Processor::create(16);
      Generator* g = Generator::create(16);
      MockVoice voices[2];
      MockVoice generators[2];
      for(int i=0; i<2; ++i){
	p->setVoice(i, &voices[i]);
	g->setVoice(i, &generators[i]);
      }
      FloatArray samples = FloatArray::create(16);
      samples.setAll(0.5);
      FloatArray block = samples.subArray(0, 8);
      p->process(block, samples.subArray(8, 8));
      CHECK_CLOSE(samples[8], 3, 1e-6);
      CHECK_CLOSE(samples[15], 3, 1e-6);
      p->process(block, block);
      CHECK_CLOSE(samples[0], 3, 1e-6);
      CHECK_CLOSE(samples[7], 3, 1e-6);
      CHECK_EQUAL(voices[0].mismatched, 0);
      CHECK_EQUAL(voices[1].mismatched, 0);
      // every voice advances by the block size
      g->generate(block);
      g->generate(block);
      CHECK_EQUAL(generators[0].generated, 16);
      CHECK_EQUAL(generators[1].generated, 16);
      CHECK_CLOSE(samples[0], 2*9, 1e-6);
      CHECK_CLOSE(samples[7], 2*16, 1e-6);
      FloatArray::destroy(samples);
      Processor::destroy(p);
      Generator::destroy(g);
    }
    {
      TEST("multi signal processor and generator with a block smaller than create()'s");
      typedef VoiceAllocatorMultiSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      typedef VoiceAllocatorMultiSignalGenerator<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Generator;
      Processor* p = Processor::create(2, 16);
      Generator* g = Generator::create(2, 16);
      MockVoice voices[2];
      MockVoice generators[2];
      for(int i=0; i<2; ++i){
	p->setVoice(i, &voices[i]);
	g->setVoice(i, &generators[i]);
      }
      FloatArray left = FloatArray::create(16);
      FloatArray right = FloatArray::create(16);
      left.setAll(0.5);
      right.setAll(0.5);
      ChannelBuffer input(left.subArray(0, 8), right.subArray(0, 8));
      ChannelBuffer output(left.subArray(8, 8), right.subArray(8, 8));
      p->process(input, output);
      CHECK_CLOSE(left[8], 3, 1e-6);
      CHECK_CLOSE(right[15], 3, 1e-6);
      p->process(input, input);
      CHECK_CLOSE(left[0], 3, 1e-6);
      CHECK_CLOSE(right[7], 3, 1e-6);
      CHECK_EQUAL(voices[0].mismatched, 0);
      CHECK_EQUAL(voices[1].mismatched, 0);
      g->generate(input);
      g->generate(input);
      CHECK_EQUAL(generators[0].generated, 16);
      CHECK_EQUAL(generators[1].generated, 16);
      CHECK_CLOSE(left[0], 2*9, 1e-6);
      CHECK_CLOSE(right[7], 2*16, 1e-6);
      FloatArray::destroy(left);
      FloatArray::destroy(right);
      Processor::destroy(p);
      Generator::destroy(g);
    }
    {
      TEST("in place at a block smaller than the input copy reuses it");
      typedef VoiceAllocatorSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      typedef VoiceAllocatorMultiSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> MultiProcessor;
      MockVoice voices[2];
      FloatArray scratch = FloatArray::create(16);
      CopyProbe<Processor>* p = new CopyProbe<Processor>(scratch);
      p->setVoice(0, &voices[0]);
      p->setVoice(1, &voices[1]);
      FloatArray samples = FloatArray::create(16);
      samples.setAll(0.5);
      p->process(samples, samples);
      const void* copy = p->copy();
      CHECK(copy != NULL);
      samples.setAll(0.5);
      p->process(samples.subArray(0, 8), samples.subArray(0, 8));
      CHECK(p->copy() == copy);
      CHECK_CLOSE(samples[7], 3, 1e-6);
      CHECK_CLOSE(samples[8], 0.5, 1e-6);
      delete p;
      FloatArray::destroy(samples);
      FloatArray::destroy(scratch);
      AudioBuffer* multiScratch = AudioBuffer::create(2, 16);
      MultiCopyProbe<MultiProcessor>* m = new MultiCopyProbe<MultiProcessor>(multiScratch);
      m->setVoice(0, &voices[0]);
      m->setVoice(1, &voices[1]);
      FloatArray left = FloatArray::create(16);
      FloatArray right = FloatArray::create(16);
      left.setAll(0.5);
      right.setAll(0.5);
      ChannelBuffer full(left, right);
      m->process(full, full);
      copy = m->copy();
      CHECK(copy != NULL);
      left.setAll(0.5);
      right.setAll(0.5);
      ChannelBuffer block(left.subArray(0, 8), right.subArray(0, 8));
      m->process(block, block);
      CHECK(m->copy() == copy);
      CHECK_CLOSE(left[7], 3, 1e-6);
      CHECK_CLOSE(right[7], 3, 1e-6);
      CHECK_CLOSE(right[8], 0.5, 1e-6);
      CHECK_EQUAL(voices[0].mismatched, 0);
      CHECK_EQUAL(voices[1].mismatched, 0);
      delete m;
      FloatArray::destroy(left);
      FloatArray::destroy(right);
      AudioBuffer::destroy(multiScratch);
    }
    {
      TEST("blocks larger than the scratch buffer are summed in chunks");
      typedef VoiceAllocatorSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Processor;
      typedef VoiceAllocatorMultiSignalProcessor<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> MultiProcessor;
      typedef VoiceAllocatorSignalGenerator<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> Generator;
      typedef VoiceAllocatorMultiSignalGenerator<PolyphonicProcessor<MockVoice, 2>, MockVoice, 2> MultiGenerator;
      {
        MockVoice voices[2];
        Processor* p = Processor::create(16);
        p->setVoice(0, &voices[0]);
        p->setVoice(1, &voices[1]);
        FloatArray samples = FloatArray::create(40);
        samples.setAll(0.5);
        p->process(samples, samples);
        for(size_t i=0; i<samples.getSize(); ++i)
          CHECK_CLOSE(samples[i], 3, 1e-6);
        CHECK_EQUAL(voices[1].mismatched, 0);
        FloatArray::destroy(samples);
        Processor::destroy(p);
      }
      {
        MockVoice voices[2];
        MultiProcessor* p = MultiProcessor::create(2, 16);
        p->setVoice(0, &voices[0]);
        p->setVoice(1, &voices[1]);
        AudioBuffer* buffer = AudioBuffer::create(2, 40);
        buffer->clear();
        buffer->add(0.5);
        p->process(*buffer, *buffer);
        for(int ch=0; ch<2; ++ch)
          for(int i=0; i<40; ++i)
            CHECK_CLOSE(buffer->getSamples(ch)[i], 3, 1e-6);
        CHECK_EQUAL(voices[1].mismatched, 0);
        AudioBuffer::destroy(buffer);
        MultiProcessor::destroy(p);
      }
      {
        MockVoice voices[2];
        Generator* g = Generator::create(16);
        g->setVoice(0, &voices[0]);
        g->setVoice(1, &voices[1]);
        FloatArray output = FloatArray::create(40);
        g->generate(output);
        // each voice counts 1 to 40, the second across three chunks
        for(size_t i=0; i<output.getSize(); ++i)
          CHECK_CLOSE(output[i], 2 * (i + 1), 1e-6);
        FloatArray::destroy(output);
        Generator::destroy(g);
      }
      {
        MockVoice voices[2];
        MultiGenerator* g = MultiGenerator::create(2, 16);
        g->setVoice(0, &voices[0]);
        g->setVoice(1, &voices[1]);
        AudioBuffer* output = AudioBuffer::create(2, 40);
        g->generate(*output);
        CHECK_CLOSE(output->getSamples(0)[0], 2, 1e-6);
        CHECK_CLOSE(output->getSamples(1)[39], 80, 1e-6);
        AudioBuffer::destroy(output);
        MultiGenerator::destroy(g);
      }
      {
        // a mono scratch buffer sums voices after the first into channel 0 only
        MockVoice voices[2];
        MultiProcessor* p = MultiProcessor::create(1, 16);
        p->setVoice(0, &voices[0]);
        p->setVoice(1, &voices[1]);
        AudioBuffer* buffer = AudioBuffer::create(2, 40);
        buffer->clear();
        buffer->add(0.5);
        p->process(*buffer, *buffer);
        CHECK_CLOSE(buffer->getSamples(0)[39], 3, 1e-6);
        CHECK_CLOSE(buffer->getSamples(1)[39], 1.5, 1e-6);
        AudioBuffer::destroy(buffer);
        MultiProcessor::destroy(p);
      }
    }
  }
};
