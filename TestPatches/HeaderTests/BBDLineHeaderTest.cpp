// Compiled on its own by `make header-tests`: BBDLine.h must include what it uses.
#include "BBDLine.h"

void bbdLineHeaderTest(float* in, float* out, size_t len){
  BBDLine* line = BBDLine::create(48000.0f);
  line->setDelay(0.3f);
  line->process(FloatArray(in, len), FloatArray(out, len));
  BBDLine::destroy(line);
}
