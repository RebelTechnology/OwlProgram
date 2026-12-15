// Compiled on its own by `make header-tests`: Mixer.h must include what it uses.
#include "Mixer.h"

void mixerHeaderTest(float* const* channels, size_t len){
  Mixer<4>* mixer = Mixer<4>::create(MIXER_HOUSEHOLDER);
  mixer->setType(MIXER_HADAMARD);
  mixer->process(channels, channels, len);
  Mixer<4>::destroy(mixer);
  TVMatrix<4>* tv = TVMatrix<4>::create(48000.0f);
  tv->setRate(0.5f);
  tv->setDepth(0.1f);
  tv->process(channels, channels, len);
  TVMatrix<4>::destroy(tv);
}
