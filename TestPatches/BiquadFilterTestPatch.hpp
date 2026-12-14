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
      for(size_t k=0; k<stages; k++)
        for(size_t n=0; n<BIQUAD_COEFFICIENTS_PER_STAGE; n++)
          CHECK_EQUAL(filter->getFilterStage(k).getCoefficients()[n], stage.getCoefficients()[n]);
      BiquadFilter::destroy(filter);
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
    FloatArray::destroy(y1);
    FloatArray::destroy(coefficients);
    FloatArray::destroy(states);
    debugMessage("All tests passed");
  }
  ~BiquadFilterTestPatch(){
    BiquadFilter::destroy(filter);
  }
  void processAudio(AudioBuffer &buffer){
    float cutoff=getParameterValue(PARAMETER_A)*12000+200;
    float resonance=10*getParameterValue(PARAMETER_B);
    FloatArray fa=buffer.getSamples(0);
    // fa.noise();
    filter->setLowPass(cutoff, resonance);
    filter->process(fa, fa, fa.getSize());
    buffer.getSamples(1).copyFrom(fa);
    }
    {
    FloatArray::destroy(coefficients);
    FloatArray::destroy(states);
  }
};

#endif // __BiquadFilterTestPatch_hpp__
