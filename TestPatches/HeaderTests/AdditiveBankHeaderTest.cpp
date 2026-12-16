// Compiled on its own by `make header-tests`: AdditiveBank.h must include what it uses.
#include "AdditiveBank.h"

void additiveBankHeaderTest(float* samples, size_t len){
  AdditiveBank* bank = AdditiveBank::create(48000, 16);
  bank->setHarmonics(16, 0.0001f);
  bank->setAmplitude(0, 0.5f);
  bank->setFrequency(440);
  static const float analysis[] = {1, 2, 0, 1, 0, 0.1f, 1, 1};
  bank->loadAnalysis(analysis, 8);
  bank->generate(FloatArray(samples, len));
  AdditiveBank::destroy(bank);
}
