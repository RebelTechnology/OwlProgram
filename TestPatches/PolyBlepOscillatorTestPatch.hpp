#include "TestPatch.hpp"
#include "PolyBlepOscillator.h"

/*
 * Unit tests for PolyBlepOscillator:
 *  - getPhase(), setPhase() and reset() act on the sounding phase: reset()
 *    after running gives the same output as a new oscillator;
 *  - a negative or above-Nyquist frequency, set or reached by FM, keeps the
 *    output bounded;
 *  - the PolyBLEP keeps aliasing well below that of a naive saw.
 */
class PolyBlepOscillatorTestPatch : public TestPatch {
public:
  static float peak(FloatArray x){
    float p = 0;
    for(size_t i=0; i<x.getSize(); ++i)
      p = max(p, fabsf(x[i]));
    return p;
  }

  // Power outside the harmonics of a signal holding a whole number of periods
  // (fundamental at bin `bin` of x), relative to the harmonics' power, in dB.
  static float aliasDb(FloatArray x, int bin){
    const int n = x.getSize();
    float mean = x.getMean();
    float total = 0;
    for(int i=0; i<n; ++i)
      total += (x[i]-mean)*(x[i]-mean);
    float harmonics = 0;
    for(int k=bin; k<n/2; k+=bin){
      float re = 0, im = 0;
      for(int i=0; i<n; ++i){
	float w = 2*float(M_PI)*float((long)k*i % n)/n;
	re += x[i]*cosf(w);
	im -= x[i]*sinf(w);
      }
      harmonics += 2*(re*re + im*im)/n;
    }
    return 10*log10f((total - harmonics)/harmonics);
  }

  static float renderAliasDb(float shape){
    // 2490 Hz: 249 periods in 4800 samples at 48 kHz, harmonics up to the 9th.
    const float sr = 48000, freq = 2490;
    const int n = 4800, bin = 249, block = 32;
    PolyBlepOscillator osc(freq, sr);
    osc.setShape(shape);
    osc.setPulseWidth(0.5f);
    FloatArray x = FloatArray::create(n);
    osc.generate(x.subArray(0, block)); // settle the parameter interpolation
    for(int i=0; i<n; i+=block)
      osc.generate(x.subArray(i, block));
    float db = aliasDb(x, bin);
    FloatArray::destroy(x);
    return db;
  }

  PolyBlepOscillatorTestPatch(){
    const float sr = 48000;
    {
      TEST("reset matches a new oscillator");
      for(float shape : {0.0f, 0.5f, 1.0f}){
	for(int run : {65, 300, 479}){ // before and after the pulse edge
	  PolyBlepOscillator used(100, sr), fresh(100, sr);
	  used.setShape(shape);
	  fresh.setShape(shape);
	  for(int i=0; i<run; ++i)
	    used.generate();
	  used.reset();
	  CHECK_CLOSE(used.getPhase(), 0.0f, 1e-6);
	  float maxDiff = 0;
	  for(int i=0; i<1000; ++i)
	    maxDiff = max(maxDiff, fabsf(used.generate() - fresh.generate()));
	  CHECK(maxDiff < 1e-5f);
	}
      }
      PolyBlepOscillator osc(100, sr);
      for(int i=0; i<65; ++i)
	osc.generate();
      osc.reset();
      CHECK_CLOSE(osc.generate(), -1.0f, 1e-5); // a saw restarts at the bottom
    }
    {
      TEST("phase accessors");
      PolyBlepOscillator osc(100, sr);
      osc.setPhase(1.0f);
      CHECK_CLOSE(osc.getPhase(), 1.0f, 1e-5);
      osc.setPhase(-M_PI/2); // wrapped into [0, 2pi)
      CHECK_CLOSE(osc.getPhase(), 3*M_PI/2, 1e-5);
      osc.setPhase(5*M_PI);
      CHECK_CLOSE(osc.getPhase(), M_PI, 1e-5);
      osc.setPhase(-1e-9f);
      CHECK(osc.getPhase() >= 0 && osc.getPhase() < 2*M_PI);
      osc.setPhase(M_PI);
      for(int i=0; i<48; ++i)
	osc.generate();
      CHECK_CLOSE(osc.getPhase(), M_PI + 48*2*M_PI*100/sr, 1e-4); // advances
    }
    {
      TEST("setPhase sets the output");
      PolyBlepOscillator saw(100, sr);
      saw.setShape(0);
      saw.generate();
      saw.setPhase(M_PI);
      CHECK_CLOSE(saw.generate(), 0.0f, 1e-5); // mid ramp
      CHECK_CLOSE(saw.generate(), 2*100/sr, 1e-5);
      PolyBlepOscillator square(100, sr);
      square.setShape(1);
      square.setPulseWidth(0.5f);
      square.generate();
      square.setPhase(1.5f*M_PI); // high half
      float out[100];
      for(int i=0; i<100; ++i)
	out[i] = square.generate();
      CHECK_CLOSE(out[0], 1.0f, 1e-5);
      CHECK(peak(FloatArray(out, 100)) < 1.0001f); // no spurious edge
      CHECK_CLOSE(out[99], 1.0f, 1e-5); // still high, 0.2 period later
    }
    {
      TEST("negative frequency stays bounded");
      const int block = 32;
      FloatArray x = FloatArray::create(block);
      FloatArray fm = FloatArray::create(block);
      PolyBlepOscillator osc(sr);
      osc.setFrequency(-100);
      CHECK(osc.getFrequency() >= 0);
      float p = 0;
      for(int b=0; b<100; ++b){
	osc.generate(x);
	p = max(p, peak(x));
      }
      CHECK(p <= 1.0001f);
      osc.setFrequency(100);
      fm.setAll(-3); // FM below -1 would reverse the oscillator
      p = 0;
      for(int b=0; b<100; ++b){
	osc.generate(x, fm);
	p = max(p, peak(x));
	p = max(p, fabsf(osc.generate(-3)));
	fm.setAll(-100);
	osc.getSamples(x, fm);
	p = max(p, peak(x));
	fm.setAll(-3);
      }
      CHECK(p <= 1.0001f);
      CHECK(osc.getPhase() >= 0 && osc.getPhase() < 2*M_PI);
      FloatArray::destroy(x);
      FloatArray::destroy(fm);
    }
    {
      TEST("above Nyquist stays bounded");
      const int block = 32;
      FloatArray x = FloatArray::create(block);
      PolyBlepOscillator osc(sr);
      osc.setFrequency(3*sr);
      CHECK(osc.getFrequency() <= sr/2);
      float p = 0;
      for(int b=0; b<100; ++b){
	osc.generate(x);
	p = max(p, peak(x));
	p = max(p, fabsf(osc.generate(10)));
      }
      CHECK(p < 1.5f);
      CHECK(osc.getPhase() >= 0 && osc.getPhase() < 2*M_PI);
      FloatArray::destroy(x);
    }
    {
      TEST("alias figure");
      // Unweighted, over the whole band: an ideal 2-point PolyBLEP saw gives
      // -27.1 dB at 2490 Hz, a naive saw -11.7 dB.
      const int n = 4800, bin = 249;
      FloatArray naive = FloatArray::create(n);
      for(int i=0; i<n; ++i){
	float p = float(i*bin % n)/n;
	naive[i] = 2*p - 1;
      }
      float naiveSaw = aliasDb(naive, bin);
      FloatArray::destroy(naive);
      float saw = renderAliasDb(0);
      float square = renderAliasDb(1);
      CHECK_CLOSE(naiveSaw, -11.7f, 0.2f); // the measure itself
      CHECK(saw < -26.5f);
      CHECK(saw < naiveSaw - 15);
      CHECK(square < -30);
    }
  }
};
