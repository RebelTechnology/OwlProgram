// Compiled on its own by `make header-tests`: SpringTank.h must include what it uses.
#include "SpringTank.h"

void springTankHeaderTest(float* buffer, size_t len){
  SpringTank* tank = SpringTank::create(48000, 20, 0);
  tank->process(buffer, buffer, len);
  SpringTank::destroy(tank);
}
