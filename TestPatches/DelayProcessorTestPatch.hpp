#include "TestPatch.hpp"
#include "DelayProcessor.h"
#include <math.h>

/*
 * Unit test for DelayProcessor, FractionalDelayProcessor and
 * FastFractionalDelayProcessor: create() returns a silent line even when the
 * heap holds garbage, and the per-sample and block process() methods delay a
 * ramp by the set (fractional) delay.
 */
class DelayProcessorTestPatch : public TestPatch {
public:
  static constexpr size_t len = 256;

  // Leave NaN in freed heap memory, so that an uncleared create() is likely
  // to see it (ASan also fills new allocations with garbage).
  static void dirtyHeap(){
    float* junk = new float[2*len];
    for(size_t i=0; i<2*len; ++i)
      junk[i] = NAN;
    delete[] junk;
  }

  template<class Processor>
  bool isSilent(Processor* proc){
    for(size_t i=0; i<len; ++i){
      float y = proc->process(0.0f);
      if(!(y == 0.0f))
	return false;
    }
    return true;
  }

  template<InterpolationMethod im>
  void checkFractionalPerSample(float delay, float expected){
    auto* proc = FractionalDelayProcessor<im>::create(len);
    proc->setDelay(delay);
    float x = 0;
    for(size_t i=0; i<2*len; ++i){ // fill and wrap the line
      float y = proc->process(x);
      if(x > expected + 2) // past the silence the line started with
	CHECK_CLOSE(y, x - expected, 1e-3);
      x += 1;
    }
    FractionalDelayProcessor<im>::destroy(proc);
  }

  DelayProcessorTestPatch(){
    {
      TEST("DelayProcessor create clears");
      dirtyHeap();
      DelayProcessor* proc = DelayProcessor::create(len);
      proc->setDelay(len/2);
      CHECK(isSilent(proc));
      DelayProcessor::destroy(proc);
    }
    {
      TEST("FractionalDelayProcessor create clears");
      dirtyHeap();
      auto* proc = FractionalDelayProcessor<LINEAR_INTERPOLATION>::create(len);
      proc->setDelay(len/2 + 0.5f);
      CHECK(isSilent(proc));
      FractionalDelayProcessor<LINEAR_INTERPOLATION>::destroy(proc);
    }
    {
      TEST("FastFractionalDelayProcessor create clears");
      dirtyHeap();
      FastFractionalDelayProcessor* proc = FastFractionalDelayProcessor::create(len);
      proc->setDelay(len/2 + 0.5f);
      CHECK(isSilent(proc));
      FastFractionalDelayProcessor::destroy(proc);
    }
    {
      TEST("DelayProcessor per-sample and block delay");
      DelayProcessor* a = DelayProcessor::create(len);
      DelayProcessor* b = DelayProcessor::create(len);
      a->setDelay(10);
      b->setDelay(10);
      FloatArray input = FloatArray::create(32);
      FloatArray output = FloatArray::create(32);
      float x = 0;
      for(int k=0; k<16; ++k){
	for(size_t i=0; i<input.getSize(); ++i)
	  input[i] = x++;
	b->process(input, output);
	for(size_t i=0; i<input.getSize(); ++i){
	  float y = a->process(input[i]);
	  if(input[i] >= 10){
	    CHECK_CLOSE(y, input[i] - 10, 1e-3);
	    CHECK_CLOSE(output[i], input[i] - 10, 1e-3);
	  }
	}
      }
      DelayProcessor::destroy(a);
      DelayProcessor::destroy(b);
      FloatArray::destroy(input);
      FloatArray::destroy(output);
    }
    {
      TEST("FractionalDelayProcessor per-sample fractional delay");
      for(float d : {0.0f, 0.25f, 1.0f, 10.5f, 10.25f, 17.75f, 200.5f}){
	checkFractionalPerSample<LINEAR_INTERPOLATION>(d, d);
	// Hermite reproduces a ramp exactly; the plain 4-point cubic doesn't.
	checkFractionalPerSample<HERMITE_INTERPOLATION>(d, d < 1 ? 1 : d);
      }
    }
    {
      TEST("FractionalDelayProcessor block fractional delay");
      for(float d : {0.0f, 0.5f, 10.5f, 10.25f, 100.75f}){
	auto* proc = FractionalDelayProcessor<LINEAR_INTERPOLATION>::create(len);
	proc->setDelay(d);
	CHECK_CLOSE(proc->getDelay(), d, 1e-6);
	FloatArray input = FloatArray::create(32);
	FloatArray output = FloatArray::create(32);
	float x = 0;
	for(int k=0; k<16; ++k){
	  for(size_t i=0; i<input.getSize(); ++i)
	    input[i] = x++;
	  proc->process(input, output);
	  if(k > 4)
	    for(size_t i=0; i<output.getSize(); ++i)
	      CHECK_CLOSE(output[i], input[i] - d, 1e-3);
	}
	FractionalDelayProcessor<LINEAR_INTERPOLATION>::destroy(proc);
	FloatArray::destroy(input);
	FloatArray::destroy(output);
      }
    }
    {
      TEST("FractionalDelayProcessor per-sample matches block");
      auto* a = FractionalDelayProcessor<HERMITE_INTERPOLATION>::create(len);
      auto* b = FractionalDelayProcessor<HERMITE_INTERPOLATION>::create(len);
      a->setDelay(33.3f);
      b->setDelay(33.3f);
      FloatArray input = FloatArray::create(32);
      FloatArray output = FloatArray::create(32);
      for(int k=0; k<16; ++k){
	for(size_t i=0; i<input.getSize(); ++i)
	  input[i] = sinf(0.1f*(k*input.getSize() + i));
	b->process(input, output);
	for(size_t i=0; i<input.getSize(); ++i)
	  CHECK_CLOSE(a->process(input[i]), output[i], 1e-5);
      }
      FractionalDelayProcessor<HERMITE_INTERPOLATION>::destroy(a);
      FractionalDelayProcessor<HERMITE_INTERPOLATION>::destroy(b);
      FloatArray::destroy(input);
      FloatArray::destroy(output);
    }
  }
};
