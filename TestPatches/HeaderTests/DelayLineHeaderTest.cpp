// Compiled on its own by `make header-tests`: DelayLine.h must include what it uses.
#include "DelayLine.h"

void delayLineHeaderTest(float* buffer, size_t len){
  DelayLine<DELAY_THIRAN>* thiran = DelayLine<DELAY_THIRAN>::create(1024);
  thiran->process(buffer, buffer, len, DelayTime(100.5f));
  DelayLine<DELAY_THIRAN>::destroy(thiran);
  DelayLine<>* line = DelayLine<>::create(1024);
  line->process(buffer, buffer, len, DelayTime(100.0f), DelayTime(200.25f));
  DelayLine<>::destroy(line);
}
