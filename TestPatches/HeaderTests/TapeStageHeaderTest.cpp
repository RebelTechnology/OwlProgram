// Compiled on its own by `make header-tests`: TapeStage.h must include what it uses.
#include "TapeStage.h"

void tapeStageHeaderTest(float* in, float* out, size_t len){
  TapeStage* stage = TapeStage::create(48000.0f);
  stage->getTransport()->setWow(0.002f);
  stage->process(in, out, len);
  TapeStage::destroy(stage);
}
