// Compiled on its own by `make header-tests`: EarlyReflections.h must include what it uses.
#include "EarlyReflections.h"

void earlyReflectionsHeaderTest(float* buffer, size_t len){
  EarlyReflections* er = EarlyReflections::create(48000, 0.1f, 64);
  er->setRoom(EarlyReflections::Room());
  er->process(buffer, buffer, len);
  EarlyReflections::destroy(er);
}
