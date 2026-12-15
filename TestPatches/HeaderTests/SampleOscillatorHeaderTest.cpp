// Compiled on its own by `make header-tests`: SampleOscillator.h must include what it uses.
#include "SampleOscillator.h"

float sampleOscillatorHeaderTest(FloatArray sample, FloatArray output){
  CosineSampleOscillator osc(48000, sample);
  osc.setRepeatMode(CosineSampleOscillator::REPEAT_REVERSE);
  osc.generate(output);
  return osc.generate();
}
