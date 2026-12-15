// Compiled on its own by `make header-tests`: Drift.h must include what it uses.
#include "Drift.h"

void driftHeaderTest(float* buffer, float* cutoff, size_t len){
  Drift* drift = Drift::create(48000, 1);
  drift->setDetune(5);
  drift->generate(FloatArray(buffer, len), FloatArray(cutoff, len));
  Drift::destroy(drift);
  RcEnvelope* env = RcEnvelope::create(48000);
  env->gate(true);
  env->process(FloatArray(buffer, len), FloatArray(buffer, len));
  RcEnvelope::destroy(env);
}
