// Compiled on its own by `make header-tests`: Ducker.h must include what it uses.
#include "Ducker.h"

void duckerHeaderTest(const float* sidechain, float* buffer, size_t len){
  Ducker* ducker = Ducker::create(48000);
  ducker->process(sidechain, buffer, buffer, len);
  Ducker::destroy(ducker);
}
