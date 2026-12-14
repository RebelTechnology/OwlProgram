// Compiled on its own by `make header-tests`: BiquadFilter.h must include what it uses.
#include "BiquadFilter.h"

void biquadFilterHeaderTest(AudioBuffer& buffer){
  StereoBiquadFilter* filter = StereoBiquadFilter::create(48000, 1);
  filter->process(buffer, buffer);
  StereoBiquadFilter::destroy(filter);
}
