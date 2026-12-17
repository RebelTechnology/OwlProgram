#include "TestPatch.hpp"
#include "AbstractSynth.h"
#include "PolyphonicProcessor.h"
#include "VoiceAllocator.h"

/*
 * The VoiceAllocator signal wrappers sum the voices after the first in chunks
 * of their scratch buffer's size. These tests render the same notes through
 * a scratch buffer of a whole block and through smaller ones (4 chunks of 8,
 * and chunks of 5 with a short last one) and check that every sample of every
 * block is the same. The voices compute sample by sample, so their output
 * doesn't depend on how a block is split.
 */
class ChunkVoice : public AbstractSynth {
  float phase = 0;
  float increment = 0;
  float level = 0;
  float decay = 0.999f;
public:
  void setFrequency(float freq){ increment = freq/48000; }
  void setGain(float gain){}
  void gate(bool state){ level = state ? 0.25f : 0; }
  void trigger(){}
  float generate(){
    float sample = (2*phase - 1)*level;
    phase += increment;
    if(phase >= 1)
      phase -= 1;
    level *= decay;
    return sample;
  }
  void generate(FloatArray output){
    for(size_t i=0; i<output.getSize(); ++i)
      output[i] = generate();
  }
  using AbstractSynth::process;
  float process(float input){
    return generate() + 0.5f*input;
  }
  void process(FloatArray input, FloatArray output){
    for(size_t i=0; i<output.getSize(); ++i)
      output[i] = process(input[i]);
  }
  /** Channel c is the voice times c+1, plus half of input channel c */
  void generate(AudioBuffer& output){
    FloatArray left = output.getSamples(0);
    generate(left);
    for(int ch=1; ch<output.getChannels(); ++ch){
      FloatArray samples = output.getSamples(ch);
      for(size_t i=0; i<samples.getSize(); ++i)
        samples[i] = left[i]*(ch+1);
    }
  }
  void process(AudioBuffer& input, AudioBuffer& output){
    generate(output);
    for(int ch=0; ch<output.getChannels(); ++ch){
      FloatArray in = input.getSamples(ch);
      FloatArray out = output.getSamples(ch);
      for(size_t i=0; i<out.getSize(); ++i)
        out[i] += 0.5f*in[i];
    }
  }
};

class VoiceAllocatorChunkTestPatch : public TestPatch {
public:
  static const int VOICES = 4;
  static const int BLOCK = 32;
  static const int BLOCKS = 6;
  typedef PolyphonicProcessor<ChunkVoice, VOICES> Allocator;
  typedef VoiceAllocatorSignalGenerator<Allocator, ChunkVoice, VOICES> Generator;
  typedef VoiceAllocatorSignalProcessor<Allocator, ChunkVoice, VOICES> Processor;
  typedef VoiceAllocatorMultiSignalGenerator<Allocator, ChunkVoice, VOICES> MultiGenerator;
  typedef VoiceAllocatorMultiSignalProcessor<Allocator, ChunkVoice, VOICES> MultiProcessor;

  template<class Wrapper>
  struct Synth {
    Wrapper* wrapper;
    ChunkVoice voices[VOICES];
    Synth(Wrapper* wrapper) : wrapper(wrapper) {
      for(int i=0; i<VOICES; ++i)
        wrapper->setVoice(i, &voices[i]);
      for(int i=0; i<VOICES; ++i)
        wrapper->process(MidiMessage::note(0, 50 + 7*i, 100));
    }
    ~Synth(){
      Wrapper::destroy(wrapper);
    }
  };

  // A different input in every block and on every channel
  static void fillInput(FloatArray input, int block, int channel){
    for(size_t i=0; i<input.getSize(); ++i)
      input[i] = 0.01f*((block*BLOCK + i)%17) - 0.03f*channel;
  }

  int reported = 0;
  // Counts the samples that differ, and reports the first of them in the first blocks that differ
  int compare(FloatArray expected, FloatArray actual, int block, int channel){
    int differ = 0;
    for(size_t i=0; i<expected.getSize(); ++i){
      if(expected[i] != actual[i]){
        if(differ++ == 0 && reported++ < 4)
          debugMessage("block, channel, first differing sample", block, channel, (int)i);
      }
    }
    return differ;
  }

  int generator(int scratch){
    Synth<Generator> one(Generator::create(BLOCK));
    Synth<Generator> chunked(Generator::create(scratch));
    FloatArray a = FloatArray::create(BLOCK);
    FloatArray b = FloatArray::create(BLOCK);
    int differ = 0;
    for(int k=0; k<BLOCKS; ++k){
      one.wrapper->generate(a);
      chunked.wrapper->generate(b);
      differ += compare(a, b, k, 0);
    }
    FloatArray::destroy(a);
    FloatArray::destroy(b);
    return differ;
  }

  int processor(int scratch, bool inPlace){
    Synth<Processor> one(Processor::create(BLOCK));
    Synth<Processor> chunked(Processor::create(scratch));
    FloatArray input = FloatArray::create(BLOCK);
    FloatArray a = FloatArray::create(BLOCK);
    FloatArray b = FloatArray::create(BLOCK);
    int differ = 0;
    for(int k=0; k<BLOCKS; ++k){
      fillInput(a, k, 0);
      fillInput(b, k, 0);
      fillInput(input, k, 0);
      if(inPlace){
        one.wrapper->process(a, a);
        chunked.wrapper->process(b, b);
      }else{
        one.wrapper->process(input, a);
        chunked.wrapper->process(input, b);
      }
      differ += compare(a, b, k, 0);
    }
    FloatArray::destroy(input);
    FloatArray::destroy(a);
    FloatArray::destroy(b);
    return differ;
  }

  int multiGenerator(int scratch, int channels){
    Synth<MultiGenerator> one(MultiGenerator::create(channels, BLOCK));
    Synth<MultiGenerator> chunked(MultiGenerator::create(channels, scratch));
    AudioBuffer* a = AudioBuffer::create(channels, BLOCK);
    AudioBuffer* b = AudioBuffer::create(channels, BLOCK);
    int differ = 0;
    for(int k=0; k<BLOCKS; ++k){
      one.wrapper->generate(*a);
      chunked.wrapper->generate(*b);
      for(int ch=0; ch<channels; ++ch)
        differ += compare(a->getSamples(ch), b->getSamples(ch), k, ch);
    }
    AudioBuffer::destroy(a);
    AudioBuffer::destroy(b);
    return differ;
  }

  int multiProcessor(int scratch, int channels, bool inPlace){
    Synth<MultiProcessor> one(MultiProcessor::create(channels, BLOCK));
    Synth<MultiProcessor> chunked(MultiProcessor::create(channels, scratch));
    AudioBuffer* input = AudioBuffer::create(channels, BLOCK);
    AudioBuffer* a = AudioBuffer::create(channels, BLOCK);
    AudioBuffer* b = AudioBuffer::create(channels, BLOCK);
    int differ = 0;
    for(int k=0; k<BLOCKS; ++k){
      for(int ch=0; ch<channels; ++ch){
        fillInput(input->getSamples(ch), k, ch);
        fillInput(a->getSamples(ch), k, ch);
        fillInput(b->getSamples(ch), k, ch);
      }
      if(inPlace){
        one.wrapper->process(*a, *a);
        chunked.wrapper->process(*b, *b);
      }else{
        one.wrapper->process(*input, *a);
        chunked.wrapper->process(*input, *b);
      }
      for(int ch=0; ch<channels; ++ch)
        differ += compare(a->getSamples(ch), b->getSamples(ch), k, ch);
    }
    AudioBuffer::destroy(input);
    AudioBuffer::destroy(a);
    AudioBuffer::destroy(b);
    return differ;
  }

  VoiceAllocatorChunkTestPatch(){
    const int scratch[] = {8, 5};
    for(int s : scratch){
      TEST("signal generator: chunked output equals one chunk's");
      CHECK_EQUAL(generator(s), 0);
      TEST("signal processor: chunked output equals one chunk's");
      CHECK_EQUAL(processor(s, false), 0);
      TEST("signal processor in place: chunked output equals one chunk's");
      CHECK_EQUAL(processor(s, true), 0);
      // stereo, and more channels than a view keeps at hand
      for(int channels : {2, 6}){
        TEST("multi signal generator: chunked output equals one chunk's");
        CHECK_EQUAL(multiGenerator(s, channels), 0);
        TEST("multi signal processor: chunked output equals one chunk's");
        CHECK_EQUAL(multiProcessor(s, channels, false), 0);
        TEST("multi signal processor in place: chunked output equals one chunk's");
        CHECK_EQUAL(multiProcessor(s, channels, true), 0);
      }
    }
  }
};
