// Compiled on its own by `make header-tests`: FreqShifter.h must include what it uses.
#include "FreqShifter.h"

void freqShifterHeaderTest(float* out, size_t len){
  FreqShifter* fs = FreqShifter::create(48000);
  fs->setShift(-120);
  fs->setMode(FreqShifter::DOWN);
  fs->setFeedback(0.3f);
  fs->setPhase(0.25f);
  fs->process(FloatArray(out, len), FloatArray(out, len));
  out[0] += fs->process(0.5f) + fs->getShift() + fs->getFeedback() + fs->getPhase() + (int)fs->getMode();
  fs->processWithShift(out, out, out, len);
  float re, im;
  fs->getHilbertTransformer().process(out[0], re, im);
  out[0] += re + im;
  FreqShifter::destroy(fs);
}
