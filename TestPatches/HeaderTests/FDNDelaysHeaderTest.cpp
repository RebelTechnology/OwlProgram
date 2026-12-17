// Compiled on its own by `make header-tests`: FDNDelays.h must include what it uses.
#include "FDNDelays.h"

int fdnDelaysHeaderTest(float sr){
  int m[8];
  FDNDelays<8>::getDefaultDelays(sr, m);
  uint16_t ways[3 * 2543 + 1];
  return FDNDelays<8>::independent(m, 8, ways, sizeof(ways) / sizeof(ways[0])) ? m[0] : FDNDelays<4>::getDefaultDelays()[0];
}
