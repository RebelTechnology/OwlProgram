// Compiled on its own by `make header-tests`: ModulatedDelay.h must include what it uses.
#include "ModulatedDelay.h"

void modulatedDelayHeaderTest(float* buffer, size_t len){
  ModulatedDelay<>* delay = ModulatedDelay<>::create(1024, 48000);
  delay->setShape(MOD_RANDOM);
  delay->setDepth(8);
  delay->setRate(2);
  delay->setDelay(DelayTime(480.0f));
  delay->process(buffer, buffer, len);
  ModulatedDelay<>::destroy(delay);
}
