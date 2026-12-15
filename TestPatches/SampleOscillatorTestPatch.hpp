#include "TestPatch.hpp"
#include "SampleOscillator.h"

/*
 * SampleOscillator plays a buffer forward, one-shot or ping-pong. The sample
 * is a ramp (data[i] = i) viewed from a longer array whose next element is a
 * NaN, so a read past the end shows in the output even with a zero
 * interpolation weight. Tests that block and
 * per-sample output are equal in every repeat mode, at rates below, at and
 * above 1, with linear and cosine interpolation; that no output reads past
 * the end; that one-shot block output is silent after the end; and that
 * ping-pong runs both ways.
 */
class SampleOscillatorTestPatch : public TestPatch {
public:
  static constexpr size_t N = 100;
  static constexpr float FILL = 1000.0f;
  float data[N + 1];

  template<InterpolationMethod im>
  void checkModes(){
    typedef SampleOscillator<im> Osc;
    const typename Osc::RepeatMode modes[] = {Osc::REPEAT_NONE, Osc::REPEAT_FORWARD, Osc::REPEAT_REVERSE};
    const float rates[] = {0.7f, 1.0f, 3.0f, 37.5f};
    const size_t blocksize = 32;
    const size_t blocks = 40;
    FloatArray sample(data, N);
    FloatArray block = FloatArray::create(blocksize);
    for(auto mode : modes){
      for(float rate : rates){
	Osc* a = Osc::create(48000, sample);
	Osc* b = Osc::create(48000, sample);
	a->setRepeatMode(mode);
	b->setRepeatMode(mode);
	a->setFrequency(rate*261.6f);
	b->setFrequency(rate*261.6f);
	float maxdiff = 0, lo = FILL, hi = -FILL;
	size_t nans = 0;
	size_t up = 0, down = 0;
	float last = -1;
	for(size_t n=0; n<blocks; ++n){
	  block.setAll(-FILL);
	  b->generate(block);
	  for(size_t i=0; i<blocksize; ++i){
	    float s = a->generate();
	    if(isnan(s) || isnan(block[i]))
	      nans++;
	    maxdiff = max(maxdiff, abs(s - block[i]));
	    lo = min(lo, block[i]);
	    hi = max(hi, block[i]);
	    if(block[i] > last)
	      up++;
	    if(block[i] < last)
	      down++;
	    last = block[i];
	  }
	}
	CHECK_EQUAL(nans, 0);
	CHECK_CLOSE(maxdiff, 0.0f, 1e-4f);
	CHECK(lo >= 0.0f);
	CHECK(hi <= N - 1 + 1e-4f);
	if(mode == Osc::REPEAT_NONE){
	  // one-shot play has ended within the run: the rest is silent
	  CHECK_EQUAL(block[blocksize - 1], 0.0f);
	}
	if(mode == Osc::REPEAT_REVERSE && rate > 0.5f){
	  CHECK(up > 10);
	  CHECK(down > 10);
	}
	Osc::destroy(a);
	Osc::destroy(b);
      }
    }
    FloatArray::destroy(block);
  }

  SampleOscillatorTestPatch(){
    for(size_t i=0; i<N; ++i)
      data[i] = i;
    data[N] = NAN;
    {
      TEST("forward play at rate 1 reads each sample");
      FloatArray sample(data, N);
      LinearSampleOscillator* osc = LinearSampleOscillator::create(48000, sample);
      osc->setFrequency(261.6f);
      for(size_t i=0; i<N; ++i)
	CHECK_CLOSE(osc->generate(), (float)i, 1e-4f);
      CHECK_EQUAL(osc->generate(), 0.0f); // one-shot: ended
      LinearSampleOscillator::destroy(osc);
    }
    {
      TEST("ping-pong turns at the last sample without reading past it");
      FloatArray sample(data, N);
      LinearSampleOscillator* osc = LinearSampleOscillator::create(48000, sample);
      osc->setRepeatMode(LinearSampleOscillator::REPEAT_REVERSE);
      osc->setFrequency(261.6f);
      float hi = 0;
      size_t nans = 0;
      for(size_t i=0; i<3*N; ++i){
	float s = osc->generate();
	if(isnan(s))
	  nans++;
	hi = max(hi, s);
      }
      CHECK_EQUAL(nans, 0);
      CHECK_CLOSE(hi, (float)(N - 1), 1e-4f);
      LinearSampleOscillator::destroy(osc);
    }
    {
      TEST("linear: block equals per-sample in every mode");
      checkModes<LINEAR_INTERPOLATION>();
    }
    {
      TEST("cosine: block equals per-sample in every mode");
      checkModes<COSINE_INTERPOLATION>();
    }
  }
};
