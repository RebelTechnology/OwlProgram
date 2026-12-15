// Compiled on its own by `make header-tests`: DcBlockingFilter.h must include what it uses.
#include "DcBlockingFilter.h"

void dcBlockingFilterHeaderTest(float* in, float* out, size_t len){
  DcBlockingFilter* filter = DcBlockingFilter::create(0.99f);
  filter->setTimeConstant(filter->getTimeConstant() * 2);
  filter->process(in, out, len);
  filter->process(FloatArray(in, len), FloatArray(out, len));
  filter->process(FloatArray(out, len));
  filter->reset();
  DcBlockingFilter::destroy(filter);
  StereoDcBlockingFilter* stereo = StereoDcBlockingFilter::create(0.99f);
  stereo->setTimeConstant(100);
  AudioBuffer* buffer = AudioBuffer::create(2, len);
  stereo->process(*buffer, *buffer);
  AudioBuffer::destroy(buffer);
  StereoDcBlockingFilter::destroy(stereo);
}
