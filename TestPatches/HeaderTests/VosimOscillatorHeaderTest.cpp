// Compiled on its own by `make header-tests`: VosimOscillator.h must include what it uses.
#include "VosimOscillator.h"

void vosimOscillatorHeaderTest(FloatArray output){
  VosimOscillator* osc = VosimOscillator::create(48000);
  osc->generate(output);
  VosimOscillator::destroy(osc);
}
