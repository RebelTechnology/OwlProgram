// Compiled on its own by `make header-tests`: LowPassGate.h must include what it uses.
#include "LowPassGate.h"

void lowPassGateHeaderTest(float* in, float* out, const float* control, size_t len){
  LowPassGate* lpg = LowPassGate::create(48000.0f);
  lpg->setMode(LowPassGate::LOWPASS);
  lpg->ping(1);
  lpg->process(in, out, len);
  lpg->process(in, out, control, len);
  LowPassGate::destroy(lpg);
}
