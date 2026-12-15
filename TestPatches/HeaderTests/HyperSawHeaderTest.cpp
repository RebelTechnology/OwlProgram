// Compiled on its own by `make header-tests`: HyperSaw.h must include what it uses.
#include "HyperSaw.h"

void hyperSawHeaderTest(float* samples, size_t len){
  HyperSaw* saw = HyperSaw::create(48000, len, 1);
  saw->setFrequency(220);
  saw->setDetune(0.5f);
  saw->setMix(0.75f);
  saw->setDrift(5);
  saw->setHighPass(true);
  saw->trigger();
  saw->generate(FloatArray(samples, len));
  saw->setMode(HyperSaw::VIRUS);
  saw->setDensity(0.5f);
  saw->setSubLevel(0.5f);
  saw->generate(FloatArray(samples, len));
  HyperSaw::destroy(saw);
}
