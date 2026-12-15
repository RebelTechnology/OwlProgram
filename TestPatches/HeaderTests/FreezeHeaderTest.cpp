// Compiled on its own by `make header-tests`: Freeze.h must include what it uses.
#include "Freeze.h"

void freezeHeaderTest(float* in, float* fb, float* out, size_t len){
  Freeze* freeze = Freeze::createFadeTime(48000.0f, 0.1f, 0.5f);
  freeze->setFrozen(true);
  freeze->process(in, fb, out, len);
  Freeze::destroy(freeze);
}
