// Compiled on its own by `make header-tests`: Diffuser.h must include what it uses.
#include "Diffuser.h"

void diffuserHeaderTest(float* const* channels, size_t len){
  Diffuser<4>* diffuser = Diffuser<4>::create(4, 100.0f);
  diffuser->setLength(80.0f);
  diffuser->process(channels, channels, len);
  Diffuser<4>::destroy(diffuser);
  AllpassFDN<4>* fdn = AllpassFDN<4>::create(50.0f, 200.0f);
  fdn->setGain(0.5f);
  fdn->process(channels, channels, len);
  AllpassFDN<4>::destroy(fdn);
}
