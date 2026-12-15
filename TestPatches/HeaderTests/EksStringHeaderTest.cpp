// Compiled on its own by `make header-tests`: EksString.h must include what it uses.
#include "EksString.h"

void eksStringHeaderTest(const float* in, float* out, size_t len){
  EksString* string = EksString::create(48000, 20);
  string->setFrequency(220);
  string->setDecay(2);
  string->setDecayStretch(0.5f);
  string->setBrightness(0.7f);
  string->setPickPosition(0.2f);
  string->setPickDirection(0.3f);
  string->pluck(0.8f);
  string->process(in, out, len);
  string->generate(out, len);
  EksString::destroy(string);
  EksStringBank* bank = EksStringBank::create(48000, 6, 40, len);
  bank->getString(0)->setFrequency(110);
  bank->setCoupling(0.1f);
  bank->setOutputGain(0.5f);
  bank->process(in, out, len);
  EksStringBank::destroy(bank);
}
