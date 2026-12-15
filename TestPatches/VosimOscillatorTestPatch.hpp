#include "TestPatch.hpp"
#include "VosimOscillator.h"

/*
 * VosimOscillator: per-sample and block output are the same signal, with and
 * without FM, at several waveshapes; the formant getters return what was set;
 * the output stays within [-1, 1].
 */
class VosimOscillatorTestPatch : public TestPatch {
public:
  static VosimOscillator* make(float sr, float freq, float f1, float f2, float shape){
    VosimOscillator* osc = VosimOscillator::create(sr);
    osc->setFrequency(freq);
    osc->setFormant1(f1);
    osc->setFormant2(f2);
    osc->setWaveshape(shape);
    return osc;
  }
  VosimOscillatorTestPatch(){
    const float sr = 48000;
    const size_t blocksize = 64;
    const size_t blocks = 40;
    {
      TEST("formant getters");
      VosimOscillator* osc = make(sr, 110, 800, 1200, 0);
      CHECK_CLOSE(osc->getFormant1(), 800.0f, 0.01f);
      CHECK_CLOSE(osc->getFormant2(), 1200.0f, 0.01f);
      VosimOscillator::destroy(osc);
    }
    {
      TEST("per-sample and block output equal");
      const float shapes[] = {0.0f, 0.5f, 1.0f};
      FloatArray block = FloatArray::create(blocksize);
      FloatArray fmblock = FloatArray::create(blocksize);
      for(float shape : shapes){
	VosimOscillator* a = make(sr, 110, 800, 1200, shape);
	VosimOscillator* b = make(sr, 110, 800, 1200, shape);
	VosimOscillator* c = make(sr, 110, 800, 1200, shape);
	FloatArray zero = FloatArray::create(blocksize);
	float maxdiff = 0, maxabs = 0;
	for(size_t n=0; n<blocks; ++n){
	  b->generate(block);
	  c->generate(fmblock, zero);
	  for(size_t i=0; i<blocksize; ++i){
	    float s = a->generate();
	    maxdiff = max(maxdiff, abs(s - block[i]));
	    maxdiff = max(maxdiff, abs(s - fmblock[i]));
	    maxabs = max(maxabs, abs(s));
	  }
	}
	CHECK_CLOSE(maxdiff, 0.0f, 1e-5f);
	CHECK(maxabs <= 1.0f + 1e-5f);
	CHECK(maxabs > 0.5f);
	FloatArray::destroy(zero);
	VosimOscillator::destroy(a);
	VosimOscillator::destroy(b);
	VosimOscillator::destroy(c);
      }
      FloatArray::destroy(block);
      FloatArray::destroy(fmblock);
    }
    {
      TEST("per-sample and block output equal with FM");
      VosimOscillator* a = make(sr, 220, 600, 1500, 0.3f);
      VosimOscillator* b = make(sr, 220, 600, 1500, 0.3f);
      FloatArray block = FloatArray::create(blocksize);
      FloatArray fm = FloatArray::create(blocksize);
      float maxdiff = 0;
      for(size_t n=0; n<blocks; ++n){
	for(size_t i=0; i<blocksize; ++i)
	  fm[i] = 0.5f*sinf(2*float(M_PI)*(n*blocksize + i)/500.0f);
	b->generate(block, fm);
	for(size_t i=0; i<blocksize; ++i)
	  maxdiff = max(maxdiff, abs(a->generate(fm[i]) - block[i]));
      }
      CHECK_CLOSE(maxdiff, 0.0f, 1e-5f);
      FloatArray::destroy(block);
      FloatArray::destroy(fm);
      VosimOscillator::destroy(a);
      VosimOscillator::destroy(b);
    }
  }
};
