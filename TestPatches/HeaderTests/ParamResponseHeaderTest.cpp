// Compiled on its own by `make header-tests`: ParamResponse.h must include what it uses.
#include "ParamResponse.h"

void paramResponseHeaderTest(float* out, float* gainFrom, float* gainTo, size_t len){
  ParamResponse* glide = ParamResponse::create(PARAM_GLIDE, 0, 1, 0.5f, 48000.0f);
  ParamResponse* fade = ParamResponse::create(PARAM_CROSSFADE, 0.01f, 2.0f, 0.25f, 48000.0f, 0.5f);
  ParamMorph<2>* morph = ParamMorph<2>::create();
  morph->add(glide, 0.0f, 1.0f);
  morph->add(fade, 0.2f, 0.8f);
  morph->set(0.5f);
  glide->process(out, len);
  fade->crossfade(gainFrom, gainTo, len);
  ParamMorph<2>::destroy(morph);
  ParamResponse::destroy(fade);
  ParamResponse::destroy(glide);
}
