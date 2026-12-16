// Compiled on its own by `make header-tests`: Decimator.h must include what it uses.
#include "Decimator.h"

void decimatorHeaderTest(float* in, float* out, size_t len){
  Decimator* d = Decimator::create(48000.0f);
  d->setRate(7300.0f);
  d->setBits(8.0f);
  d->setDither(true);
  d->setMode(Decimator::BANDLIMITED);
  d->process(in, out, len);
  out[0] = d->process(in[0]) + d->quantise(in[0]);
  Decimator::destroy(d);
}
