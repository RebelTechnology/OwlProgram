// Compiled on its own by `make header-tests`: FDNToneCorrector.h must include what it uses.
#include "FDNToneCorrector.h"

float fdnToneCorrectorHeaderTest(float* left, float* right, size_t len){
  float e[FDNToneCorrector::BANDS], t[FDNToneCorrector::BANDS];
  for(size_t k = 0; k < FDNToneCorrector::BANDS; ++k)
    e[k] = FDNToneCorrector::lineEnergy(2.0f - 0.1f * k, 1500.0f, 48000.0f);
  FDNToneCorrector tone;
  tone.setGain(FDNToneCorrector::design(e, 5, t), 1024, false);
  tone.applyGain(left, right, len);
  return t[0];
}
