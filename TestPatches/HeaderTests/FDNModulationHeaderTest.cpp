// Compiled on its own by `make header-tests`: FDNModulation.h must include what it uses.
#include "FDNModulation.h"

void fdnModulationHeaderTest(DelayLine<NO_INTERPOLATION>* line, float* out, size_t len){
  FDNModulation<4, true> mod;
  float loss[T60Filter::BANDS];
  fdnInterpolationLoss(48000.0f, 14.0f, false, loss);
  int delay = 1000;
  const int limit = fdnModulationSpans(1, &line, &delay, &delay, 14.0f, mod.span, mod.offsetFrom, mod.offsetTo, 32);
  fdnModulationStep(1, mod.wander, mod.span, mod.offsetFrom, mod.offsetTo, 14.0f, 0.06f);
  fdnModulatedRead(line, out, NULL, delay, delay, mod.offsetFrom[0], mod.offsetTo[0], 0, 32, min(len, (size_t)limit), true);
}
