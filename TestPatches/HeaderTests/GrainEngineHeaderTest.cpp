// Compiled on its own by `make header-tests`: GrainEngine.h must include what it uses.
#include "GrainEngine.h"

void grainEngineHeaderTest(float* in, float* left, float* right, size_t len){
  GrainEngine* grains = GrainEngine::create(48000, 48000, 32, 1);
  grains->setDensity(40);
  grains->setJitter(0.5f);
  grains->setDuration(0.08f);
  grains->setDurationScatter(0.3f);
  grains->setPitch(1.5f);
  grains->setPitchScatter(2);
  grains->setReverse(0.2f);
  grains->setPosition(0.3f);
  grains->setPositionScatter(0.1f);
  grains->setWindowShape(0.4f);
  grains->setSpread(0.7f);
  grains->process(FloatArray(in, len), FloatArray(left, len), FloatArray(right, len));
  grains->setRecording(false);
  grains->trigger();
  grains->generate(FloatArray(left, len));
  grains->load(FloatArray(in, len));
  GrainEngine::destroy(grains);
}
