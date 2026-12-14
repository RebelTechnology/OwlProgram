// Compiled on its own by `make header-tests`: PitchShifter.h must include what it uses.
#include "PitchShifter.h"

void pitchShifterHeaderTest(float* samples, size_t len){
  PitchShifter<>* shifter = PitchShifter<>::create(2400, len);
  shifter->setShift(12);
  shifter->process(samples, samples, len);
  PitchShifter<>::destroy(shifter);
}
