// Compiled on its own by `make header-tests`: ZdfLadder.h must include what it uses.
#include "ZdfLadder.h"

void zdfLadderHeaderTest(float* in, float* out, const float* cutoff, size_t len){
  ZdfLadder* ladder = ZdfLadder::create(48000.0f);
  ladder->setMode(ZdfLadder::HQ);
  ladder->setOversampling(true);
  ladder->process(in, out, len);
  ladder->process(in, out, cutoff, len);
  ZdfLadder::destroy(ladder);
}
