////////////////////////////////////////////////////////////////////////////////////////////////////

/*
 
 
 LICENSE:
 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.
 
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.
 
 You should have received a copy of the GNU General Public License
 along with this program.  If not, see <http://www.gnu.org/licenses/>.
 
 */


/* created by the OWL team 2013 */


////////////////////////////////////////////////////////////////////////////////////////////////////

#ifndef __BiquadFilterTestPatch_hpp__
#define __BiquadFilterTestPatch_hpp__

#include "TestPatch.hpp"
#include "BiquadFilter.h"

/*
 * Unit test for BiquadFilter and FilterStage:
 *  - every stage of a cascade gets the FilterStage coefficients;
 *  - an out-of-place cascade, an in-place cascade and a reference DF2T
 *    applied stage by stage give the same output;
 *  - setAllPass() is stable and has unit magnitude response.
 * Magnitudes are measured as the RMS ratio of a settled sine with a whole
 * number of periods in the measurement window.
 */
static float biquadTestRms(FloatArray a){
  float s = 0;
  for(size_t i=0; i<a.getSize(); ++i)
    s += a[i]*a[i];
  return sqrtf(s/a.getSize());
}

/* integer frequency and sample rate, so the phase is reduced exactly */
static void biquadTestSine(FloatArray a, size_t freq, size_t sr){
  for(size_t i=0; i<a.getSize(); ++i)
    a[i] = sinf(2*float(M_PI)*((freq*i)%sr)/sr);
}

static float biquadTestMaxError(FloatArray a, FloatArray b){
  float e = 0;
  for(size_t i=0; i<a.getSize(); ++i)
    e = max(e, fabsf(a[i]-b[i]));
  return e;
}

/* Direct Form 2 Transposed, one stage, with the CMSIS sign convention
 * y = b0 x + d1; d1 = b1 x + a1 y + d2; d2 = b2 x + a2 y */
static void biquadTestReference(FloatArray co, FloatArray x, FloatArray y){
  float d1 = 0, d2 = 0;
  for(size_t n=0; n<x.getSize(); ++n){
    float in = x[n];
    float out = co[0]*in + d1;
    d1 = co[1]*in + co[3]*out + d2;
    d2 = co[2]*in + co[4]*out;
    y[n] = out;
  }
}

class BiquadFilterTestPatch : public TestPatch {
public:
  BiquadFilterTestPatch(){
    const size_t sr = 48000;
    // 4800 samples hold a whole number of periods of any multiple of 10 Hz
    const size_t skip = 9600;
    const size_t window = 4800;
    const size_t len = skip+window;
    FloatArray x = FloatArray::create(len);
    FloatArray y = FloatArray::create(len);
    FloatArray yref = FloatArray::create(len);
    FloatArray coefficients = FloatArray::create(BIQUAD_COEFFICIENTS_PER_STAGE);
    FloatArray states = FloatArray::create(BIQUAD_STATE_VARIABLES_PER_STAGE);
    FilterStage stage(coefficients, states);
    auto tail = [&](FloatArray a){ return a.subArray(skip, window); };
    {
      TEST("cascade stages get the FilterStage coefficients");
      const size_t stages = 3;
      BiquadFilter* filter = BiquadFilter::create(sr, stages);
      filter->setLowPass(1200, 2);
      stage.setLowPass(1200, 2, sr);
      // every stage is a copy of the first; the first matches FilterStage to rounding
      // (BiquadFilter computes omega as fc*(pi/sr), FilterStage as (fc*pi)/sr)
      for(size_t k=0; k<stages; k++)
        for(size_t n=0; n<BIQUAD_COEFFICIENTS_PER_STAGE; n++){
          CHECK_EQUAL(filter->getFilterStage(k).getCoefficients()[n], filter->getFilterStage(0).getCoefficients()[n]);
          CHECK_CLOSE(filter->getFilterStage(k).getCoefficients()[n], stage.getCoefficients()[n], 1e-6f);
        }
      BiquadFilter::destroy(filter);
    }
    for(size_t stages=1; stages<=3; ++stages){
      TEST("in-place, out-of-place and reference cascades agree");
      FloatArray x1 = FloatArray::create(len);
      x.noise();
      stage.setLowPass(1200, 2, sr);
      x1.copyFrom(x);
      for(size_t k=0; k<stages; ++k){
        biquadTestReference(coefficients, x1, yref);
        x1.copyFrom(yref);
      }
      BiquadFilter* filter = BiquadFilter::create(sr, stages);
      filter->setLowPass(1200, 2);
      filter->process(x, y);
      CHECK(biquadTestMaxError(y, yref) < 1e-4f);
      BiquadFilter::destroy(filter);
      filter = BiquadFilter::create(sr, stages);
      filter->setLowPass(1200, 2);
      x1.copyFrom(x);
      filter->process(x1);
      CHECK(biquadTestMaxError(x1, y) < 1e-6f);
      BiquadFilter::destroy(filter);
      FloatArray::destroy(x1);
    }
    {
      TEST("cascade attenuation adds per stage");
      const float q = FilterStage::BUTTERWORTH_Q;
      biquadTestSine(x, 4000, sr);
      BiquadFilter* one = BiquadFilter::create(sr, 1);
      one->setLowPass(1000, q);
      one->process(x, y);
      float db1 = 20*log10f(biquadTestRms(tail(y))/biquadTestRms(tail(x)));
      BiquadFilter* two = BiquadFilter::create(sr, 2);
      two->setLowPass(1000, q);
      two->process(x, y);
      float db2 = 20*log10f(biquadTestRms(tail(y))/biquadTestRms(tail(x)));
      debugMessage("lowpass 1k at 4k dB: 1 stage, 2 stages", db1, db2);
      CHECK(db1 < -20);
      CHECK_CLOSE(db2, 2*db1, 0.01f);
      BiquadFilter::destroy(one);
      BiquadFilter::destroy(two);
    }
    {
      TEST("allpass has unit magnitude");
      const float fcs[] = {100, 1000, 5000};
      const float qs[] = {0.5f, FilterStage::BUTTERWORTH_Q, 4};
      const size_t freqs[] = {50, 200, 1000, 3000, 10000, 20000};
      float worst = 0;
      for(float fc : fcs){
        for(float q : qs){
          for(size_t f : freqs){
            biquadTestSine(x, f, sr);
            BiquadFilter* filter = BiquadFilter::create(sr, 1);
            filter->setAllPass(fc, q);
            filter->process(x, y);
            float db = 20*log10f(biquadTestRms(tail(y))/biquadTestRms(tail(x)));
            if(!check_close(db, 0, 0.01f, "allpass |H| not 0 dB", __LINE__))
              debugMessage("fc, q, f", fc, q, (float)f);
            worst = max(worst, fabsf(db));
            BiquadFilter::destroy(filter);
          }
        }
      }
      debugMessage("allpass max ||H| - 0 dB|", worst);
    }
    FloatArray::destroy(x);
    FloatArray::destroy(y);
    FloatArray::destroy(yref);
    FloatArray::destroy(coefficients);
    FloatArray::destroy(states);
  }
};

#endif // __BiquadFilterTestPatch_hpp__
