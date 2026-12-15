#include "TestPatch.hpp"
#include "MorphingOscillator.h"
#include "SineOscillator.h"
#include "RampOscillator.h"
#include "SquareWaveOscillator.h"

/*
 * MorphingOscillator crossfades two of N oscillators. Tests that it is safe
 * before its oscillators are set, that morph() clamps its index (negative and
 * above 1), that the crossfade matches the two oscillators' outputs per sample
 * and per block, and that an oscillator entering the pair takes over the
 * sounding phase and frequency.
 */
class MorphingOscillatorTestPatch : public TestPatch {
public:
  MorphingOscillatorTestPatch(){
    const float sr = 48000;
    const size_t blocksize = 32;
    {
      TEST("safe before setOscillator");
      MorphingOscillator* morph = MorphingOscillator::create(3, blocksize);
      morph->setFrequency(440);
      morph->setPhase(1);
      morph->reset();
      CHECK_EQUAL(morph->getFrequency(), 0.0f);
      CHECK_EQUAL(morph->getPhase(), 0.0f);
      CHECK_EQUAL(morph->generate(), 0.0f);
      CHECK_EQUAL(morph->generate(0.1f), 0.0f);
      morph->morph(0.5f);
      CHECK_EQUAL(morph->generate(), 0.0f);
      FloatArray out = FloatArray::create(blocksize);
      FloatArray fm = FloatArray::create(blocksize);
      out.noise();
      morph->generate(out);
      CHECK_EQUAL(out.getRms(), 0.0f);
      out.noise();
      morph->generate(out, fm);
      CHECK_EQUAL(out.getRms(), 0.0f);
      FloatArray::destroy(out);
      FloatArray::destroy(fm);
      MorphingOscillator::destroy(morph);
    }
    {
      TEST("safe after one setOscillator");
      MorphingOscillator* morph = MorphingOscillator::create(3, blocksize);
      SineOscillator* sine = SineOscillator::create(sr);
      SineOscillator* ref = SineOscillator::create(sr);
      morph->setOscillator(0, sine);
      morph->setFrequency(1000);
      ref->setFrequency(1000);
      CHECK_CLOSE(morph->getFrequency(), 1000.0f, 0.01f);
      for(int i=0; i<10; ++i)
	CHECK_CLOSE(morph->generate(), ref->generate(), 1e-6f);
      // the pair (0, 1) has an unset oscillator: morph() keeps the sounding one
      morph->morph(0.25f);
      CHECK_CLOSE(morph->generate(), ref->generate(), 1e-6f);
      SineOscillator::destroy(sine);
      SineOscillator::destroy(ref);
      MorphingOscillator::destroy(morph);
    }
    {
      TEST("morph clamps negative and above-one values");
      MorphingOscillator* morph = MorphingOscillator::create(3, blocksize);
      SineOscillator* sine = SineOscillator::create(sr);
      RampOscillator* ramp = RampOscillator::create(sr);
      SquareWaveOscillator* square = SquareWaveOscillator::create(sr);
      morph->setOscillator(0, sine);
      morph->setOscillator(1, ramp);
      morph->setOscillator(2, square);
      morph->setFrequency(500);
      morph->morph(-0.5f);
      CHECK(morph->getOscillator(0) == sine);
      morph->reset();
      SineOscillator* ref = SineOscillator::create(sr);
      ref->setFrequency(500);
      for(int i=0; i<20; ++i)
	CHECK_CLOSE(morph->generate(), ref->generate(), 1e-6f);
      morph->morph(-1e9f);
      morph->morph(7.0f);
      morph->reset();
      SquareWaveOscillator* sref = SquareWaveOscillator::create(sr);
      sref->setFrequency(500);
      for(int i=0; i<20; ++i)
	CHECK_CLOSE(morph->generate(), sref->generate(), 1e-6f);
      SineOscillator::destroy(ref);
      SquareWaveOscillator::destroy(sref);
      SineOscillator::destroy(sine);
      RampOscillator::destroy(ramp);
      SquareWaveOscillator::destroy(square);
      MorphingOscillator::destroy(morph);
    }
    {
      TEST("crossfade per sample and per block");
      SineOscillator* a = SineOscillator::create(sr);
      RampOscillator* b = RampOscillator::create(sr);
      SineOscillator* ra = SineOscillator::create(sr);
      RampOscillator* rb = RampOscillator::create(sr);
      MorphingOscillator* morph = MorphingOscillator::create(2, blocksize);
      morph->setOscillator(0, a);
      morph->setOscillator(1, b);
      morph->morph(0.3f);
      morph->setFrequency(220);
      ra->setFrequency(220);
      rb->setFrequency(220);
      for(int i=0; i<50; ++i){
	float l = ra->generate();
	float h = rb->generate();
	CHECK_CLOSE(morph->generate(), l + (h - l)*0.3f, 1e-5f);
      }
      FloatArray out = FloatArray::create(blocksize);
      morph->generate(out);
      for(size_t i=0; i<blocksize; ++i){
	float l = ra->generate();
	float h = rb->generate();
	CHECK_CLOSE(out[i], l*0.7f + h*0.3f, 1e-5f);
      }
      FloatArray::destroy(out);
      MorphingOscillator::destroy(morph);
      SineOscillator::destroy(a);
      RampOscillator::destroy(b);
      SineOscillator::destroy(ra);
      RampOscillator::destroy(rb);
    }
    {
      TEST("entering oscillator takes phase and frequency");
      SineOscillator* a = SineOscillator::create(sr);
      SineOscillator* b = SineOscillator::create(sr);
      SineOscillator* c = SineOscillator::create(sr);
      MorphingOscillator* morph = MorphingOscillator::create(3, blocksize);
      morph->setOscillator(0, a);
      morph->setOscillator(1, b);
      morph->setOscillator(2, c);
      morph->morph(0);
      morph->setFrequency(300);
      for(int i=0; i<37; ++i)
	morph->generate();
      float phase = a->getPhase();
      morph->morph(1);
      CHECK(morph->getOscillator(2) == c);
      CHECK_CLOSE(c->getFrequency(), 300.0f, 0.01f);
      CHECK_CLOSE(c->getPhase(), phase, 1e-5f);
      CHECK_CLOSE(b->getPhase(), phase, 1e-5f);
      MorphingOscillator::destroy(morph);
      SineOscillator::destroy(a);
      SineOscillator::destroy(b);
      SineOscillator::destroy(c);
    }
    {
      TEST("single oscillator");
      SineOscillator* a = SineOscillator::create(sr);
      MorphingOscillator* morph = MorphingOscillator::create(1, blocksize);
      morph->setOscillator(0, a);
      morph->morph(0.5f);
      morph->morph(-0.5f);
      morph->setFrequency(100);
      CHECK_CLOSE(morph->getFrequency(), 100.0f, 0.01f);
      CHECK(abs(morph->generate()) <= 1.0f);
      MorphingOscillator::destroy(morph);
      SineOscillator::destroy(a);
    }
  }
};
