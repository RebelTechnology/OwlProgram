// Compiled on its own by `make header-tests`: Allpass.h must include what it uses.
#include "Allpass.h"

void allpassHeaderTest(float* buffer, size_t len){
  Allpass<>* inner = Allpass<>::create(DelayTime(100.0f), 0.5f);
  NestedAllpass<Allpass<>>* nested = NestedAllpass<Allpass<>>::create(DelayTime(300.0f), 0.5f, inner);
  nested->process(buffer, buffer, len);
  NestedAllpass<Allpass<>>::destroy(nested);
  Allpass<>::destroy(inner);
  ModAllpass<>* mod = ModAllpass<>::create(48000.0f, 200.0f, 8.0f, 0.5f);
  mod->setRate(1.0f);
  mod->process(buffer, buffer, len);
  ModAllpass<>::destroy(mod);
}
