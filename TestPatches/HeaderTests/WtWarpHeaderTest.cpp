// Compiled on its own by `make header-tests`: WtWarp.h must include what it uses.
#include "WtWarp.h"

void wtWarpHeaderTest(float* samples, float* fm, size_t len){
  MipWavetable* bank = MipWavetable::create(48000, 4, 256);
  WtWarp* osc = WtWarp::create(bank);
  osc->setMode(WtWarp::SYNC);
  osc->setAmount(0.5f);
  osc->setFrequency(440);
  osc->generate(FloatArray(samples, len), FloatArray(fm, len));
  WtWarp::destroy(osc);
  MipWavetable::destroy(bank);
}
