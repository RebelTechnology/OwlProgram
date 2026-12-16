// Compiled on its own by `make header-tests`: StepLfo.h must include what it uses.
#include "StepLfo.h"

void stepLfoHeaderTest(float* out, size_t len){
  StepLfo* lfo = StepLfo::create(48000);
  lfo->setSteps(8);
  lfo->setStep(0, 1, StepLfo::SINE);
  lfo->setStepLevel(1, -0.5f);
  lfo->setStepCurve(2, StepLfo::EXP_UP);
  lfo->setStepGlide(3, false);
  lfo->setGlide(0.25f);
  lfo->setSync(3, 16);
  lfo->setTempo(128);
  lfo->setClockPpqn(24);
  lfo->setClockTimeout(0.5f);
  lfo->setAmplitude(0.8f);
  lfo->setRetrigger(true);
  lfo->gate(true);
  lfo->midi(0xfa);
  lfo->tick();
  lfo->generate(FloatArray(out, len));
  out[0] += lfo->generate() + lfo->getPhase() + lfo->getStep() + lfo->getTempo() + lfo->getStepSamples();
  StepLfo::destroy(lfo);
}
