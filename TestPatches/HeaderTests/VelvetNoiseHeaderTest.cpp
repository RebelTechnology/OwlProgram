// Compiled on its own by `make header-tests`: VelvetNoise.h must include what it uses.
#include "VelvetNoise.h"

void velvetNoiseHeaderTest(float* buffer, size_t len){
  DarkVelvet* dark = DarkVelvet::create(48000, 0.1f, 1000);
  dark->process(buffer, buffer, len);
  DarkVelvet::destroy(dark);
}
