// Compiled on its own by `make header-tests`: FDN.h must include what it uses.
#include "FDN.h"

void fdnHeaderTest(float* buffer, size_t len){
  FDN<8>* fdn = FDN<8>::create(48000);
  fdn->process(buffer, buffer, len);
  FDN<8>::destroy(fdn);
  ModulatedFDN<4>* mod = ModulatedFDN<4>::create(48000);
  mod->setSlicedDesign(true);
  mod->setModulationDepth(14.0f);
  mod->process(buffer, buffer, len);
  ModulatedFDN<4>::destroy(mod);
}
