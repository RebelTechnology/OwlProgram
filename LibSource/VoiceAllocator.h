#ifndef __VoiceAllocator_h__
#define __VoiceAllocator_h__

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include "MidiProcessor.h"
#include "FloatArray.h"
#include "SignalGenerator.h"
#include "SignalProcessor.h"
#include "AudioBuffer.h"
#include "message.h"

/**
 * Buffer helpers for the voice-summing signal wrappers below.
 */
class VoiceAllocatorBuffers {
public:
  /** True if the two arrays share any sample */
  static bool overlaps(FloatArray a, FloatArray b){
    uintptr_t a0 = (uintptr_t)a.getData();
    uintptr_t b0 = (uintptr_t)b.getData();
    return a0 < b0 + b.getSize()*sizeof(float) && b0 < a0 + a.getSize()*sizeof(float);
  }
  /** True if any channel of one buffer shares a sample with any channel of the other */
  static bool overlaps(AudioBuffer& a, AudioBuffer& b){
    for(int i=0; i<a.getChannels(); ++i)
      for(int j=0; j<b.getChannels(); ++j)
        if(overlaps(a.getSamples(i), b.getSamples(j)))
          return true;
    return false;
  }
  /**
   * The first channels, and a range of samples, of another buffer. The arrays
   * of up to CACHED channels are looked up once, when the view is made, so
   * that the chunk loops below build their views once a block and reading a
   * view makes no call to the other buffer.
   */
  class View : public AudioBuffer {
    static constexpr int CACHED = 4;
    AudioBuffer* buffer;
    FloatArray cached[CACHED];
    int channels;
    int offset;
    int size;
  public:
    View(AudioBuffer* buffer, int channels, int size) :
      View(buffer, channels, 0, size) {}
    View(AudioBuffer* buffer, int channels, int offset, int size) :
      buffer(buffer), channels(channels), offset(offset), size(size) {
      ASSERT(channels <= buffer->getChannels() && offset + size <= buffer->getSize(), "Buffer too small");
      for(int i=0; i<channels && i<CACHED; ++i)
        cached[i] = buffer->getSamples(i);
    }
    /** Move the view to another range of samples of the same buffer */
    void setRange(int offset, int size){
      ASSERT(offset + size <= buffer->getSize(), "Buffer too small");
      this->offset = offset;
      this->size = size;
    }
    FloatArray getSamples(int channel){
      FloatArray samples = channel < CACHED ? cached[channel] : buffer->getSamples(channel);
      return samples.subArray(offset, size);
    }
    int getChannels(){
      return channels;
    }
    int getSize(){
      return size;
    }
    void clear(){
      for(int i=0; i<channels; ++i)
        getSamples(i).clear();
    }
  };
};

template<class SynthVoice, int VOICES>
class VoiceAllocator : public MidiProcessor {
protected:
  SynthVoice* voice[VOICES];
  float pb_range = 2/8192.0f;
  float mod_range = 0.5f/127.0f;
  bool dosustain = false;
  uint16_t rpn_id = 0;
  uint8_t rpn_msb = 0;
  uint8_t tuning_semitones = 69;
  static float noteToFrequency(float note){
    return 440 * exp2f((note - 69) / 12);
  }
  static float frequencyToNote(float freq){
    return 12 * log2f(freq / 440) + 69;
  }
public:
  float getPitchBendRange(){
    return voice[0]->getPitchBendRange();
  }
  /**
   * Set pitch bend range in semitones.
   * Does not update the frequency; effective from next pitch bend change
   */
  void setPitchBendRange(float range){
    for(int i=0; i<VOICES; ++i)
      voice[i]->setPitchBendRange(range);
  }
  /**
   * Set modulation depth range, from 0 to 1.0
   */
  void setModulationDepthRange(float range){
    for(int i=0; i<VOICES; ++i)
      voice[i]->setModulationDepthRange(range);
  }
  /**
   * Set the MIDI velocity dynamic range in dB, default 72dB
   */
  void setDynamicRange(float range){
    for(int i=0; i<VOICES; ++i)
      voice[i]->setDynamicRange(range);    
  }
  float getTuning(){
    return voice[0]->getTuning();
  }
  void setTuning(float frequency){
    for(int i=0; i<VOICES; ++i)
      voice[i]->setTuning(frequency);
  }
  void allNotesOff() {
    for(int i=0; i<VOICES; ++i)
      voice[i]->gate(false);      
  }
  // todo: unison note on/off
  void allNotesOn() {
    for(int i=0; i<VOICES; ++i)
      voice[i]->gate(true);
  }
  void setVoice(size_t index, SynthVoice* obj){
    if(index < VOICES)
      voice[index] = obj;
  }
  SynthVoice* getVoice(size_t index){
    if(index < VOICES)
      return voice[index];
    return NULL;
  }
  void setParameter(uint8_t parameter_id, float value){
    for(int i=0; i<VOICES; ++i)
      voice[i]->setParameter(parameter_id, value);
  }
  void sustain(MidiMessage msg){
    setSustain(msg.getControllerValue() > 63);
  }
  bool getSustain(){
    return dosustain;
  }
  void setSustain(bool value){
    if(value != dosustain && !value)
      sustainOff();
    dosustain = value;
  }
  virtual void sustainOff(){}
  virtual void rpn(uint16_t id, uint8_t msb, uint8_t lsb, MidiMessage msg){
    switch(id){
    case MIDI_RPN_PITCH_BEND_RANGE: {
      float semitones = msb + lsb/100.0f; // semitones and cents
      setPitchBendRange(semitones);
      break;
    }
    case MIDI_RPN_FINE_TUNING: {
      // The MSB and LSB together form a 14-bit value that sets the tuning in semitones,
      // with a +/- 1 semitone range, where 0x2000 is A440 tuning
      // MIDI note 69 is Middle A, 440Hz concert pitch
      float semitones = tuning_semitones + (((msb << 7) | lsb) - 8192) / 8192.0f;
      setTuning(noteToFrequency(semitones));
      break;
    }
    case MIDI_RPN_COARSE_TUNING: {
      // Setting the coarse tuning adjusts the tuning in semitones, where 0x40 is A440 tuning.
      // Setting coarse tuning resets fine tuning.
      // Only the coarse data entry / MSB is used.
      tuning_semitones = 69 + msb - 0x40;
      setTuning(noteToFrequency(tuning_semitones));
      break;
    }
    case MIDI_RPN_MODULATION_DEPTH_RANGE: {
      setModulationDepthRange(((msb << 7) | lsb) / 16384.0f);
      break;
    }
    }
  }
  void controlChange(MidiMessage msg){
    switch(msg.getControllerNumber()){
    case MIDI_CC_MODULATION:
      modulate(msg);
      break;
    case MIDI_CC_SUSTAIN:
      sustain(msg);
      break;
    case MIDI_ALL_NOTES_OFF:
      allNotesOff();
      break;
    // case MIDI_CC_DATA_INCR: // Data Button Increment
    // case MIDI_CC_DATA_DECR: // Data Button Decrement
    // The parameter number's MSB and LSB may come in either order.
    case MIDI_CC_RPN_LSB:
      rpn_id = (rpn_id & 0x3f80) | msg.getControllerValue();
      break;
    case MIDI_CC_RPN_MSB:
      rpn_id = (rpn_id & 0x7f) | (msg.getControllerValue() << 7);
      break;
    case MIDI_CC_NRPN_LSB:
    case MIDI_CC_NRPN_MSB:
      // NRPNs are not supported: deselect, so that their data entry is ignored
      rpn_id = MIDI_RPN_RESET;
      break;
    case MIDI_CC_DATAENTRY_MSB: // Data Entry MSB
      rpn_msb = msg.getControllerValue();
      rpn(rpn_id, rpn_msb, 0, msg); // call rpn callback with zero LSB
      break;
    case MIDI_CC_DATAENTRY_LSB: // Data Entry LSB
      rpn(rpn_id, rpn_msb, msg.getControllerValue(), msg);
      break;
    }
  }
};

template<class Allocator, class SynthVoice, int VOICES>
class VoiceAllocatorSignalGenerator : public Allocator, public SignalGenerator {
  static_assert(std::is_base_of<VoiceAllocator<SynthVoice, VOICES>, Allocator>::value, "Allocator must derive from VoiceAllocator");
  typedef VoiceAllocatorSignalGenerator<Allocator, SynthVoice, VOICES> MyClass;
protected:
  FloatArray buffer;
public:
  template <typename... Args>
  VoiceAllocatorSignalGenerator(FloatArray buffer, Args&&... args) :
    Allocator(std::forward<Args>(args)...), buffer(buffer) {}
  VoiceAllocatorSignalGenerator(const VoiceAllocatorSignalGenerator&) = delete;
  VoiceAllocatorSignalGenerator& operator=(const VoiceAllocatorSignalGenerator&) = delete;
  virtual ~VoiceAllocatorSignalGenerator(){};
  float generate(){
    float sample = this->voice[0]->generate();
    for(int i=1; i<VOICES; ++i)
      sample += this->voice[i]->generate();
    return sample;
  }
  /**
   * Voices after the first run in chunks of the scratch buffer's size, so a
   * block larger than the buffer passed to the constructor is still summed.
   */
  void generate(FloatArray output){
    this->voice[0]->generate(output);
    size_t step = buffer.getSize();
    for(size_t pos=0; step > 0 && pos < output.getSize(); pos += step){
      FloatArray out = output.subArray(pos, std::min(step, output.getSize() - pos));
      FloatArray scratch = buffer.subArray(0, out.getSize());
      for(int i=1; i<VOICES; ++i){
        this->voice[i]->generate(scratch);
        out.add(scratch);
      }
    }
  }
  static MyClass* create(size_t blocksize){
    FloatArray buffer = FloatArray::create(blocksize);    
    return new MyClass(buffer);
  }
  static void destroy(MyClass* obj){
    FloatArray::destroy(obj->buffer);
    delete obj;
  }
};

template<class Allocator, class SynthVoice, int VOICES>
class VoiceAllocatorSignalProcessor : public Allocator, public SignalProcessor {
  static_assert(std::is_base_of<VoiceAllocator<SynthVoice, VOICES>, Allocator>::value, "Allocator must derive from VoiceAllocator");
  typedef VoiceAllocatorSignalProcessor<Allocator, SynthVoice, VOICES> MyClass;
protected:
  FloatArray buffer;
  FloatArray input_copy;
public:
  /**
   * Processing in place (input and output sharing any sample) needs a copy of
   * the input: create() allocates it, otherwise the first in-place block does.
   */
  template <typename... Args>
  VoiceAllocatorSignalProcessor(FloatArray buffer, Args&&... args) :
    Allocator(std::forward<Args>(args)...), buffer(buffer) {}
  VoiceAllocatorSignalProcessor(const VoiceAllocatorSignalProcessor&) = delete;
  VoiceAllocatorSignalProcessor& operator=(const VoiceAllocatorSignalProcessor&) = delete;
  virtual ~VoiceAllocatorSignalProcessor(){
    FloatArray::destroy(input_copy);
  }
  using MidiProcessor::process;
  float process(float input){
    float sample = 0;
    for(int i=0; i<VOICES; ++i)
      sample += this->voice[i]->process(input);
    return sample;
  }
  void process(FloatArray input, FloatArray output){
    if(VoiceAllocatorBuffers::overlaps(input, output)){
      // the first voice overwrites the input that the others still read
      if(input_copy.getSize() < input.getSize()){
        FloatArray::destroy(input_copy);
        input_copy = FloatArray::create(input.getSize());
      }
      FloatArray copy = input_copy.subArray(0, input.getSize());
      copy.copyFrom(input);
      input = copy;
    }
    this->voice[0]->process(input, output);
    // voices after the first run in chunks of the scratch buffer's size
    size_t size = std::min(input.getSize(), output.getSize());
    size_t step = buffer.getSize();
    for(size_t pos=0; step > 0 && pos < size; pos += step){
      size_t len = std::min(step, size - pos);
      FloatArray in = input.subArray(pos, len);
      FloatArray out = output.subArray(pos, len);
      FloatArray scratch = buffer.subArray(0, len);
      for(int i=1; i<VOICES; ++i){
        this->voice[i]->process(in, scratch);
        out.add(scratch);
      }
    }
  }
  static MyClass* create(size_t blocksize){
    FloatArray buffer = FloatArray::create(blocksize);    
    MyClass* obj = new MyClass(buffer);
    obj->input_copy = FloatArray::create(blocksize);
    return obj;
  }
  static void destroy(MyClass* obj){
    FloatArray::destroy(obj->buffer);
    delete obj;
  }
};

template<class Allocator, class SynthVoice, int VOICES>
class VoiceAllocatorMultiSignalGenerator : public Allocator, public MultiSignalGenerator {
  static_assert(std::is_base_of<VoiceAllocator<SynthVoice, VOICES>, Allocator>::value, "Allocator must derive from VoiceAllocator");
  typedef VoiceAllocatorMultiSignalGenerator<Allocator, SynthVoice, VOICES> MyClass;
protected:
  AudioBuffer* buffer;
public:
  template <typename... Args>
  VoiceAllocatorMultiSignalGenerator(AudioBuffer* buffer, Args&&... args) :
    Allocator(std::forward<Args>(args)...), buffer(buffer) {}
  VoiceAllocatorMultiSignalGenerator(const VoiceAllocatorMultiSignalGenerator&) = delete;
  VoiceAllocatorMultiSignalGenerator& operator=(const VoiceAllocatorMultiSignalGenerator&) = delete;
  virtual ~VoiceAllocatorMultiSignalGenerator(){};
  /**
   * Voices after the first run in chunks of the scratch buffer's size, on as
   * many channels as both the scratch buffer and the output have: further
   * output channels, and every channel with an empty scratch buffer, get the
   * first voice only.
   */
  void generate(AudioBuffer& output){
    this->voice[0]->generate(output);
    int channels = std::min(output.getChannels(), buffer->getChannels());
    int size = output.getSize();
    int step = buffer->getSize();
    int len = std::min(step, size);
    VoiceAllocatorBuffers::View out(&output, channels, 0, len);
    VoiceAllocatorBuffers::View scratch(buffer, channels, len);
    for(int pos=0; step > 0 && pos < size; pos += step){
      len = std::min(step, size - pos);
      out.setRange(pos, len);
      scratch.setRange(0, len);
      for(int i=1; i<VOICES; ++i){
        this->voice[i]->generate(scratch);
        out.add(scratch);
      }
    }
  }
  static MyClass* create(size_t channels, size_t blocksize){
    AudioBuffer* buffer = AudioBuffer::create(channels, blocksize);
    return new MyClass(buffer);
  }
  static void destroy(MyClass* obj){
    AudioBuffer::destroy(obj->buffer);
    delete obj;
  }
};

template<class Allocator, class SynthVoice, int VOICES>
class VoiceAllocatorMultiSignalProcessor : public Allocator, public MultiSignalProcessor {
  static_assert(std::is_base_of<VoiceAllocator<SynthVoice, VOICES>, Allocator>::value, "Allocator must derive from VoiceAllocator");
  typedef VoiceAllocatorMultiSignalProcessor<Allocator, SynthVoice, VOICES> MyClass;
protected:
  AudioBuffer* buffer;
  AudioBuffer* input_copy = NULL;
public:
  /**
   * Processing in place (any output channel sharing a sample with any input
   * channel) needs a copy of the input: create() allocates it, otherwise the
   * first in-place block does.
   */
  template <typename... Args>
  VoiceAllocatorMultiSignalProcessor(AudioBuffer* buffer, Args&&... args) :
    Allocator(std::forward<Args>(args)...), buffer(buffer) {}
  VoiceAllocatorMultiSignalProcessor(const VoiceAllocatorMultiSignalProcessor&) = delete;
  VoiceAllocatorMultiSignalProcessor& operator=(const VoiceAllocatorMultiSignalProcessor&) = delete;
  virtual ~VoiceAllocatorMultiSignalProcessor(){
    AudioBuffer::destroy(input_copy);
  }
  using MidiProcessor::process;
  /** True if any input channel shares a sample with any output channel */
  static bool aliases(AudioBuffer& input, AudioBuffer& output){
    return VoiceAllocatorBuffers::overlaps(input, output);
  }
  void process(AudioBuffer& input, AudioBuffer& output){
    if(VoiceAllocatorBuffers::overlaps(input, output)){
      // the first voice overwrites the input that the others still read
      if(input_copy == NULL || input_copy->getChannels() < input.getChannels() ||
         input_copy->getSize() < input.getSize()){
        AudioBuffer::destroy(input_copy);
        input_copy = AudioBuffer::create(input.getChannels(), input.getSize());
      }
      VoiceAllocatorBuffers::View copy(input_copy, input.getChannels(), input.getSize());
      copy.copyFrom(input);
      sum(copy, input_copy, output);
    }else{
      sum(input, &input, output);
    }
  }
protected:
  /**
   * Voices after the first run in chunks of the scratch buffer's size. The
   * chunks read source, which holds input's samples from its first sample on,
   * rather than input, which may be a view of it.
   */
  void sum(AudioBuffer& input, AudioBuffer* source, AudioBuffer& output){
    this->voice[0]->process(input, output);
    int channels = std::min(output.getChannels(), buffer->getChannels());
    int size = std::min(input.getSize(), output.getSize());
    int step = buffer->getSize();
    int len = std::min(step, size);
    VoiceAllocatorBuffers::View in(source, input.getChannels(), 0, len);
    VoiceAllocatorBuffers::View out(&output, channels, 0, len);
    VoiceAllocatorBuffers::View scratch(buffer, channels, len);
    for(int pos=0; step > 0 && pos < size; pos += step){
      len = std::min(step, size - pos);
      in.setRange(pos, len);
      out.setRange(pos, len);
      scratch.setRange(0, len);
      for(int i=1; i<VOICES; ++i){
        this->voice[i]->process(in, scratch);
        out.add(scratch);
      }
    }
  }
public:
  static MyClass* create(size_t channels, size_t blocksize){
    AudioBuffer* buffer = AudioBuffer::create(channels, blocksize);
    MyClass* obj = new MyClass(buffer);
    obj->input_copy = AudioBuffer::create(channels, blocksize);
    return obj;
  }
  static void destroy(MyClass* obj){
    AudioBuffer::destroy(obj->buffer);
    delete obj;
  }
};


#endif /* __VoiceAllocator_h__ */
