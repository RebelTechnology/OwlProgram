// Compiled on its own by `make header-tests`: DiodeLadder.h must include what it uses.
#include "DiodeLadder.h"

void diodeLadderHeaderTest(float* in, float* out, size_t len){
  DiodeLadder* filter = DiodeLadder::create(48000);
  filter->setCutoff(800);
  filter->setResonance(0.9f);
  filter->process(FloatArray(in, len), FloatArray(out, len));
  DiodeLadder::destroy(filter);
}
