// Compiled on its own by `make header-tests`: PhaseVocoder.h must include what it uses.
#include "PhaseVocoder.h"

void phaseVocoderHeaderTest(float* samples, size_t len){
  PhaseVocoder* pv = PhaseVocoder::create(48000, 1024, 256);
  pv->setRatio(1.5f);
  pv->setBlur(0.2f);
  pv->capture();
  pv->setMorph(0.5f);
  pv->setFrozen(true);
  pv->process(FloatArray(samples, len), FloatArray(samples, len));
  PhaseVocoder::destroy(pv);
}
