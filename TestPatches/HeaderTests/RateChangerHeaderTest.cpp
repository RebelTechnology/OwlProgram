// Compiled on its own by `make header-tests`: RateChanger.h must include what it uses.
#include "RateChanger.h"

void rateChangerHeaderTest(float* samples, size_t len){
  RateChanger* rc = RateChanger::create(len, 0.5f);
  rc->setRatio(0.5f);
  size_t m = rc->down(samples, samples, len);
  rc->up(samples, m, samples, len);
  RateChanger::destroy(rc);
}
