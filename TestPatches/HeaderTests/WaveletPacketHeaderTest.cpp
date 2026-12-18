// Compiled on its own by `make header-tests`: WaveletPacket.h must include what it uses.
#include "WaveletPacket.h"

void waveletPacketHeaderTest(float* out, size_t len){
  WaveletPacket* wp = WaveletPacket::create(48000, 4);
  wp->setGain(3, 0.5f);
  wp->setGains(1);
  wp->setSource(2, 5);
  wp->scramble(7, 3);
  wp->unscramble();
  wp->setNoise(0.25f);
  wp->setSeed(3);
  wp->setEnergyTime(0.2f);
  wp->freezeEnergy(false);
  wp->setEnergy(1, 0.01f);
  wp->process(FloatArray(out, len), FloatArray(out, len));
  out[0] += wp->process(0.5f) + wp->getEnergy(1) + wp->getGain(3) + wp->getNoise() + wp->getEnergyTime()
    + wp->getBandLow(2) + wp->getBandHigh(2) + (float)(wp->getSource(2) + wp->getBand(1000.0f) + wp->getLatency()
    + wp->getDepth() + wp->getBands() + wp->getFrameSize() + wp->getBandSize() + wp->isEnergyFrozen());
  float* c = new float[wp->getFrameSize()];
  float* x = new float[wp->getFrameSize()];
  for(size_t n = 0; n < wp->getFrameSize(); ++n)
    x[n] = out[n % len];
  wp->analyse(x, c);
  wp->modify(c);
  wp->synthesise(c, x);
  out[0] += x[0];
  delete[] c;
  delete[] x;
  WaveletPacket::destroy(wp);
}
