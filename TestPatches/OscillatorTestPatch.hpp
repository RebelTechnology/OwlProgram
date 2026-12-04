#include "TestPatch.hpp"
#include "RampOscillator.h"
#include "TriangleOscillator.h"
#include "SquareWaveOscillator.h"

/*
 * Unit tests for the basic (non-antialiased) oscillators. Each oscillator's
 * documented contract is asserted from its description, not its implementation:
 *  - RampOscillator "generates rising output values from -1 to 1";
 *  - InvertedRampOscillator "generates falling output values from 1 to -1";
 *  - TriangleOscillator produces a bipolar [-1, 1] triangle;
 *  - SquareWaveOscillator produces +/-1 with a settable pulse width.
 * Shared Oscillator contracts (range, frequency/phase accessors, reset, and
 * block == per-sample generation) are checked too.
 */
class OscillatorTestPatch : public TestPatch {
public:
  OscillatorTestPatch(){
    {
      TEST("frequency accessor");
      RampOscillator osc;
      osc.setSampleRate(48000);
      osc.setFrequency(440);
      CHECK_CLOSE(osc.getFrequency(), 440, 0.01); // frequency round-trips
      osc.setSampleRate(44100); // changing sr preserves frequency
      CHECK_CLOSE(osc.getFrequency(), 440, 0.1);
    }
    {
      TEST("ramp rises from -1 to 1");
      RampOscillator* osc = RampOscillator::create(48000);
      osc->setFrequency(100);
      osc->reset();
      float first = osc->generate();
      float prev = first;
      bool rising = true;
      for(int i=0; i<400; ++i){ // less than one full period at 48k/100Hz
	float s = osc->generate();
	CHECK(s >= -1.0001f && s <= 1.0001f); // documented output range
	if(s < prev - 1.0f) ; // phase wrap, ignore
	else if(s < prev) rising = false;
	prev = s;
      }
      CHECK(rising);                 // monotonically rising within a period
      CHECK_CLOSE(first, -1.0f, 0.01); // starts at the bottom of the range
      RampOscillator::destroy(osc);
    }
    {
      TEST("inverted ramp falls");
      InvertedRampOscillator osc(48000);
      osc.setFrequency(100);
      osc.reset();
      float first = osc.generate();
      CHECK_CLOSE(first, 1.0f, 0.01); // starts at the top
      float a = osc.generate();
      float b = osc.generate();
      CHECK(b <= a);                  // falling
    }
    {
      TEST("triangle range and symmetry");
      TriangleOscillator* osc = TriangleOscillator::create(48000);
      osc->setFrequency(200);
      osc->reset();
      float peak = -2, trough = 2;
      for(int i=0; i<2000; ++i){
	float s = osc->generate();
	CHECK(s >= -1.0001f && s <= 1.0001f); // bipolar [-1, 1]
	if(s > peak) peak = s;
	if(s < trough) trough = s;
      }
      CHECK_CLOSE(peak, 1.0f, 0.05);   // reaches +1
      CHECK_CLOSE(trough, -1.0f, 0.05); // reaches -1
      TriangleOscillator::destroy(osc);
    }
    {
      TEST("antialiased triangle follows the naive triangle");
      // A leaky-integrated polyblep square: a rounded triangle, lagging the
      // naive one by a fraction of a period.
      const float sr = 48000, freq = 440;
      AntialiasedTriangleOscillator* aa = AntialiasedTriangleOscillator::create(sr);
      TriangleOscillator naive(sr);
      aa->setFrequency(freq);
      naive.setFrequency(freq);
      aa->reset();
      naive.reset();
      const int settle = 4800, n = 2400, period = sr/freq;
      FloatArray a = FloatArray::create(n);
      FloatArray t = FloatArray::create(n + period);
      for(int i=0; i<settle; ++i){
	aa->generate();
	naive.generate();
      }
      aa->generate(a);
      naive.generate(t);
      float best = 0, peak = 0;
      for(int lag=0; lag<period; ++lag){
	float ab = 0, aa2 = 0, tt = 0;
	for(int i=0; i<n; ++i){
	  ab += a[i]*t[i+lag];
	  aa2 += a[i]*a[i];
	  tt += t[i+lag]*t[i+lag];
	}
	float corr = ab/sqrtf(aa2*tt);
	if(corr > best)
	  best = corr;
      }
      for(int i=0; i<n; ++i)
	peak = max(peak, fabsf(a[i]));
      CHECK(best > 0.95f);              // same shape and period
      CHECK(peak > 0.85f && peak < 1.0f); // close to the naive +/-1 range
      FloatArray::destroy(a);
      FloatArray::destroy(t);
      AntialiasedTriangleOscillator::destroy(aa);
    }
    {
      TEST("antialiased triangle corrects both square edges");
      // Undo the leaky integrator to recover the square it integrates. That
      // square differs from the naive one only within one sample of its
      // rising (phase 0) and falling (phase 0.5) edges, by at most 1.
      const float sr = 48000;
      for(float freq : {50.0f, 440.0f, 2000.0f}){
	AntialiasedTriangleOscillator* aa = AntialiasedTriangleOscillator::create(sr);
	aa->setFrequency(freq);
	aa->reset();
	const float incr = freq*(1.0f/sr); // as Oscillator::setFrequency
	const float lambda = incr*2*float(M_PI);
	float phase = 0, prev = 0, maxOff = 0, maxOn = 0;
	int rising = 0, falling = 0;
	for(int i=0; i<9600; ++i){
	  float y = aa->generate();
	  float square = (y - prev)/lambda + prev;
	  float b = square - (phase < 0.5f ? 1 : -1);
	  prev = y;
	  float fromRising = min(phase, 1 - phase);
	  float fromFalling = fabsf(phase - 0.5f);
	  if(fromRising < incr){
	    if(fabsf(b) > 0.01f) ++rising;
	    maxOn = max(maxOn, fabsf(b));
	  }else if(fromFalling < incr){
	    if(fabsf(b) > 0.01f) ++falling;
	    maxOn = max(maxOn, fabsf(b));
	  }else{
	    maxOff = max(maxOff, fabsf(b));
	  }
	  phase += incr;
	  if(phase >= 1)
	    phase -= 1;
	}
	CHECK(rising > 0);         // rising edge corrected
	CHECK(falling > 0);        // falling edge corrected
	CHECK(maxOn <= 1.001f);    // polyblep is at most 1
	CHECK(maxOff < 0.001f);    // naive square elsewhere
	AntialiasedTriangleOscillator::destroy(aa);
      }
    }
    {
      TEST("antialiased triangle stable up to fs/2");
      // The leaky integrator must stay stable and bounded at every frequency
      // up to Nyquist, including above fs/pi where its coefficient would
      // exceed 2.
      const float sr = 48000;
      for(float freq : {1000.0f, 7000.0f, 7639.4f, 10000.0f, 15000.0f, 15300.0f, 16000.0f, 17000.0f, 20000.0f, 23000.0f, 24000.0f}){
	AntialiasedTriangleOscillator* aa = AntialiasedTriangleOscillator::create(sr);
	aa->setFrequency(freq);
	aa->reset();
	bool finite = true;
	float peak = 0;
	for(int i=0; i<48000; ++i){
	  float s = aa->generate();
	  finite = finite && isfinite(s);
	  peak = max(peak, fabsf(s));
	}
	CHECK(finite);
	CHECK(peak <= 1.0f);
	AntialiasedTriangleOscillator::destroy(aa);
      }
    }
    {
      TEST("square is bipolar two valued");
      SquareWaveOscillator* osc = SquareWaveOscillator::create(48000);
      osc->setFrequency(500);
      osc->reset();
      int highs = 0, lows = 0;
      for(int i=0; i<2000; ++i){
	float s = osc->generate();
	CHECK(s == 1.0f || s == -1.0f); // output is exactly +/-1
	if(s > 0) ++highs; else ++lows;
      }
      // Default pulse width is 0.5, so roughly equal time high and low.
      CHECK(highs > 0 && lows > 0);
      CHECK_CLOSE((float)highs, (float)lows, 2000*0.1f); // within 10%
      SquareWaveOscillator::destroy(osc);
    }
    {
      TEST("square pulse width");
      SquareWaveOscillator* osc = SquareWaveOscillator::create(48000);
      osc->setFrequency(500);
      osc->setPulseWidth(0.25f); // high for a quarter of the period
      osc->reset();
      int highs = 0;
      const int n = 4000;
      for(int i=0; i<n; ++i)
	if(osc->generate() > 0) ++highs;
      CHECK_CLOSE((float)highs/n, 0.25f, 0.05); // duty cycle tracks pulse width
      SquareWaveOscillator::destroy(osc);
    }
    {
      TEST("reset restores phase");
      TriangleOscillator osc(48000);
      osc.setFrequency(123);
      osc.reset();
      float a0 = osc.generate();
      for(int i=0; i<37; ++i) osc.generate();
      osc.reset();
      float a1 = osc.generate();
      CHECK_CLOSE(a0, a1, 0.0001); // same output after reset
    }
    {
      TEST("block equals per sample");
      RampOscillator o1(48000), o2(48000);
      o1.setFrequency(377);
      o2.setFrequency(377);
      o1.reset();
      o2.reset();
      FloatArray block = FloatArray::create(512);
      o1.generate(block);
      for(size_t i=0; i<512; ++i)
	CHECK_CLOSE(block[i], o2.generate(), 0.0001);
      FloatArray::destroy(block);
    }
  }
};
