// Compiled on its own by `make header-tests`: BlepOsc.h must include what it uses.
#include "BlepOsc.h"

void blepOscHeaderTest(float* samples, float* fm, size_t len){
  BlepOsc* osc = BlepOsc::create(440, 48000);
  osc->setWaveform(BlepOsc::PULSE);
  osc->setSyncMode(BlepOsc::SYNC_HARD);
  osc->setSyncFrequency(220);
  osc->generate(FloatArray(samples, len), FloatArray(fm, len));
  BlepOsc::destroy(osc);
}
