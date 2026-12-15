// Compiled on its own by `make header-tests`: Korg35.h must include what it uses.
#include "Korg35.h"

void korg35HeaderTest(float* in, float* out, const float* cutoff, size_t len){
  Korg35* filter = Korg35::create(48000.0f);
  filter->setMode(Korg35::HIGHPASS);
  filter->process(in, out, len);
  filter->process(in, out, cutoff, len);
  Korg35::destroy(filter);
}
