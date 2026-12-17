// Compiled on its own by `make header-tests`: FDNCoupling.h must include what it uses.
#include "FDNCoupling.h"

void fdnCouplingHeaderTest(float* const* lines, size_t len){
  float phi[4 * 4];
  fdnCouplingRotations<4>(0.3f, phi);
  fdnCouple<4, 2, 32>(lines, phi, len);
  fdnCouple<2, 4, 32>(lines, phi, len);
}
