// Compiled on its own by `make header-tests`: DspHelpers.h must include what it uses.
#include "DspHelpers.h"

float dspHelpersHeaderTest(float f){
  float w[4], c[3];
  hermiteWeights(f, w);
  lagrange3Weights(f, w + 1);
  firstOrderLowShelf(c, 0.9f, 0.5f, tanf(f));
  return w[0] + c[0] + quarterSine(f) + (isPrime((int32_t)f) ? 1 : 0);
}
