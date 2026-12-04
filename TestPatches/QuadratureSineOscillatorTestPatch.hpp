#include "TestPatch.hpp"
#include "QuadratureSineOscillator.h"

class QuadratureSineOscillatorTestPatch : public TestPatch {
public:
  static double phaseError(double a, double b){
    return fabs(remainder(a - b, 2 * M_PI));
  }
  QuadratureSineOscillatorTestPatch(){
    {
      TEST("ctor");
      QuadratureSineOscillator osc;
      osc.setSampleRate(16000);
      osc.setFrequency(440);
      CHECK_EQUAL(osc.getSampleRate(), 16000);
      CHECK_EQUAL((int)osc.getFrequency(), 440);
      osc = QuadratureSineOscillator();
      osc.setSampleRate(32000);
      CHECK_EQUAL(osc.getFrequency(), 0.0f);
      CHECK_EQUAL(osc.getSampleRate(), 32000);
    }
    {
      TEST("create");
      QuadratureSineOscillator* osc = QuadratureSineOscillator::create(32000);
      osc->setFrequency(120);
      CHECK_EQUAL(osc->getSampleRate(), 32000);
      CHECK_EQUAL(osc->getFrequency(), 120);
      QuadratureSineOscillator::destroy(osc);
    }
    {
      TEST("setSampleRate");
      QuadratureSineOscillator* osc = QuadratureSineOscillator::create(44100);
      osc->setFrequency(321);
      CHECK_EQUAL(osc->getSampleRate(), 44100);
      CHECK_EQUAL(osc->getFrequency(), 321);
      osc->setSampleRate(48000);
      CHECK_EQUAL((int)osc->getSampleRate(), 48000);
      CHECK_EQUAL(osc->getFrequency(), 321); // check that frequency is the same
      QuadratureSineOscillator::destroy(osc);      
    }
    {
      TEST("compareBlockAndSampleBased");
      QuadratureSineOscillator* osc1 = QuadratureSineOscillator::create(48000);
      QuadratureSineOscillator* osc2 = QuadratureSineOscillator::create(48000);
      osc1->setFrequency(480);      
      osc2->setFrequency(480);      
      AudioBuffer* s1 = AudioBuffer::create(2, 1000);
      AudioBuffer* s2 = AudioBuffer::create(2, 1000);
      ComplexFloatArray cmp = ComplexFloatArray::create(1000);
      osc1->generate(cmp);
      cmp.copyTo(s1->getSamples(0), s1->getSamples(1));
      for(size_t i=0; i<1000; ++i) {
        ComplexFloat sample = osc2->generate();
        s2->getSamples(0)[i] = sample.re;
        s2->getSamples(1)[i] = sample.im;
      }
      for(size_t i=0; i<1000; ++i) {
        CHECK_CLOSE(cmp[i].re, s2->getSamples(0)[i], 0.00002);
        CHECK_CLOSE(cmp[i].im, s2->getSamples(1)[i], 0.00002);
        CHECK_CLOSE(s1->getSamples(0)[i], s2->getSamples(0)[i], 0.00002);
        CHECK_CLOSE(s1->getSamples(1)[i], s2->getSamples(1)[i], 0.00002);
      }
      osc1->generate(cmp);
      for(size_t i=0; i<1000; ++i) {
        ComplexFloat sample = osc2->generate();
        s2->getSamples(0)[i] = sample.re;
        s2->getSamples(1)[i] = sample.im;
      }
      for(size_t i=0; i<1000; ++i) {
        CHECK_CLOSE(cmp[i].re, s2->getSamples(0)[i], 0.00002);
        CHECK_CLOSE(cmp[i].im, s2->getSamples(1)[i], 0.00002);
      }
      AudioBuffer::destroy(s1);
      AudioBuffer::destroy(s2);
      ComplexFloatArray::destroy(cmp);
      QuadratureSineOscillator::destroy(osc1);
      QuadratureSineOscillator::destroy(osc2);
    }
    {
      TEST("phase does not drift");
      // 60 s against a double-precision phase, block and per-sample paths.
      // The frequency error is bounded by the float precision of freq/sr
      // (6e-8 relative); a float phase accumulator is off by 1e-5 to 2e-3.
      const float sr = 48000;
      const float freqs[] = {0.05f, 0.5f, 3.5f, 20.0f, 440.0f, 5000.0f};
      ComplexFloatArray block = ComplexFloatArray::create(32);
      for(float f : freqs){
        for(int perSample = 0; perSample < 2; ++perSample){
          QuadratureSineOscillator* osc = QuadratureSineOscillator::create(sr);
          osc->setFrequency(f);
          const long blocks = 60L * (long)sr / 32;
          for(long b = 0; b < blocks; ++b){
            if(perSample)
              for(int j = 0; j < 32; ++j)
                block[j] = osc->generate();
            else
              osc->generate(block);
          }
          double t = blocks * 32 - 1; // time of block[31], in samples
          double err = phaseError(atan2(block[31].im, block[31].re), 2 * M_PI * f * t / sr);
          CHECK(fabs(err) < 2 * M_PI * (1e-7 * f * 60 + 1e-6)); // relative frequency error under 1e-7
          CHECK_CLOSE(block[31].getMagnitude(), 1.0f, 1e-5f);
          QuadratureSineOscillator::destroy(osc);
        }
      }
      ComplexFloatArray::destroy(block);
    }
    {
      TEST("phase accessors");
      QuadratureSineOscillator osc;
      osc.setSampleRate(48000);
      osc.setFrequency(1000);
      osc.setPhase(M_PI / 2);
      CHECK_CLOSE(osc.getPhase(), M_PI / 2, 1e-5f);
      ComplexFloat s = osc.generate();
      CHECK_CLOSE(s.re, 0.0f, 1e-5f);
      CHECK_CLOSE(s.im, 1.0f, 1e-5f);
      osc.setPhase(-M_PI / 2); // wraps into [0, 2pi)
      CHECK_CLOSE(osc.getPhase(), 3 * M_PI / 2, 1e-5f);
      osc.setPhase(5 * M_PI);
      CHECK_CLOSE(osc.getPhase(), M_PI, 1e-5f);
      osc.reset();
      CHECK_CLOSE(osc.getPhase(), 0.0f, 1e-6f);
      s = osc.generate();
      CHECK_CLOSE(s.re, 1.0f, 1e-6f);
      CHECK_CLOSE(s.im, 0.0f, 1e-6f);
      CHECK_CLOSE(osc.getPhase(), 2 * M_PI * 1000 / 48000, 1e-6f);
    }
    {
      TEST("frequency modulation");
      // Block fm scales the frequency by (1 + fm); per-sample fm adds fm
      // cycles per sample to the phase.
      const float sr = 48000;
      QuadratureSineOscillator* osc = QuadratureSineOscillator::create(sr);
      osc->setFrequency(100);
      ComplexFloatArray block = ComplexFloatArray::create(480);
      FloatArray fm = FloatArray::create(480);
      fm.setAll(1.0f); // double the frequency: 200 Hz
      for(int i = 0; i < 100; ++i)
        osc->generate(block, fm);
      // 100 blocks of 480 samples at 200 Hz: an exact number of cycles
      CHECK(phaseError(osc->getPhase(), 0) < 1e-4);
      fm.setAll(-0.5f); // half the frequency, 50 Hz: half a cycle per 480 samples
      osc->generate(block, fm);
      CHECK(phaseError(osc->getPhase(), M_PI) < 1e-4);
      osc->reset();
      osc->generate(0.25f); // a quarter cycle on top of 100 Hz
      CHECK(phaseError(osc->getPhase(), 2 * M_PI * (0.25 + 100 / sr)) < 1e-5);
      osc->generate(-0.5f);
      CHECK(phaseError(osc->getPhase(), 2 * M_PI * (0.75 + 200 / sr)) < 1e-5);
      FloatArray::destroy(fm);
      ComplexFloatArray::destroy(block);
      QuadratureSineOscillator::destroy(osc);
    }
    {
      TEST("feedback oscillators track phase");
      // With zero feedback both feedback variants are plain quadrature sines.
      const float sr = 48000, f = 3.5f;
      FeedbackQuadratureSineOscillator* a = FeedbackQuadratureSineOscillator::create(sr);
      ComplexFeedbackQuadratureSineOscillator* b = ComplexFeedbackQuadratureSineOscillator::create(sr);
      a->setFrequency(f);
      b->setFrequency(f);
      ComplexFloatArray ba = ComplexFloatArray::create(32);
      ComplexFloatArray bb = ComplexFloatArray::create(32);
      const long blocks = 60L * (long)sr / 32;
      for(long i = 0; i < blocks; ++i){
        a->generate(ba);
        b->generate(bb);
      }
      double t = blocks * 32 - 1;
      double ref = 2 * M_PI * f * t / sr;
      CHECK(phaseError(atan2(ba[31].im, ba[31].re), ref) < 2 * M_PI * (1e-7 * f * 60 + 1e-6));
      CHECK(phaseError(atan2(bb[31].im, bb[31].re), ref) < 2 * M_PI * (1e-7 * f * 60 + 1e-6));
      a->setFeedback(0.5f);
      b->setFeedback(ComplexFloat(0.5f, 0.25f));
      bool finite = true;
      for(int i = 0; i < 100; ++i){
        a->generate(ba);
        b->generate(bb);
        for(int j = 0; j < 32; ++j)
          finite = finite && isfinite(ba[j].re) && isfinite(ba[j].im) && isfinite(bb[j].re) && isfinite(bb[j].im);
      }
      CHECK(finite);
      ComplexFloatArray::destroy(ba);
      ComplexFloatArray::destroy(bb);
      FeedbackQuadratureSineOscillator::destroy(a);
      ComplexFeedbackQuadratureSineOscillator::destroy(b);
    }
  }
};
