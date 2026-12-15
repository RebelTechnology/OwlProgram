#include "PolyBlepOscillator.h"
#include "basicmaths.h"

// The stmlib phase only wraps upwards, and needs less than one cycle per sample.
static constexpr float MIN_NFREQ = 0.0f;
static constexpr float MAX_NFREQ = 0.5f;

static inline float clampFrequency(float nfreq){
  return clamp(nfreq, MIN_NFREQ, MAX_NFREQ);
}

PolyBlepOscillator::PolyBlepOscillator(float sr):
  mul(1.0f/sr),
  nfreq(0.0f), 
  shape(0.5f), 
  pw(0.5f) {
  osc.Init();
}

PolyBlepOscillator::PolyBlepOscillator(float freq, float sr):
  mul(1.0f/sr),
  shape(0.5f), 
  pw(0.5f) {
  setFrequency(freq);
  osc.Init();
}

void PolyBlepOscillator::setSampleRate(float sr){
  mul = 1.0f/sr;
}

float PolyBlepOscillator::getSampleRate(){
  return 1.0f/mul;
}

void PolyBlepOscillator::setFrequency(float freq){
  nfreq = clampFrequency(mul*freq);
}

float PolyBlepOscillator::getFrequency(){
  return nfreq/mul;
}

void PolyBlepOscillator::setShape(float value){
  shape = value;
}

float PolyBlepOscillator::getShape(){
  return shape;
}

void PolyBlepOscillator::setPulseWidth(float value){
  pw = value;
}

float PolyBlepOscillator::getPulseWidth(){
  return pw;
}

float PolyBlepOscillator::getPhase(){
  return osc.getSlavePhase()*2*float(M_PI);
}

void PolyBlepOscillator::setPhase(float phase){
  float p = phase*float(1/(2*M_PI));
  p -= floorf(p);
  osc.setSlavePhase(p < 1.0f ? p : 0.0f); // a tiny negative p rounds up to 1
}

float PolyBlepOscillator::generate(){
  float sample;
  osc.Render<true>(nfreq, pw, shape, &sample, 1);
  return sample;
}

float PolyBlepOscillator::generate(float fm){
  float sample;
  osc.Render<true>(clampFrequency(nfreq*(1+fm)), pw, shape, &sample, 1);
  return sample;
}

void PolyBlepOscillator::generate(FloatArray output){
  osc.Render<true>(nfreq, pw, shape, output, output.getSize());
}

void PolyBlepOscillator::generate(FloatArray output, FloatArray fm){
  output.copyFrom(fm);
  output.multiply(nfreq); // scale by base frequency
  output.add(nfreq); // add base frequency : freq = nfreq + nfreq*fm
  output.clip(MIN_NFREQ, MAX_NFREQ);
  osc.Render<true>(output, pw, shape, output, output.getSize());
}

void PolyBlepOscillator::getSamples(FloatArray output, FloatArray freqs){
  freqs.multiply(mul); // normalise frequencies
  freqs.clip(MIN_NFREQ, MAX_NFREQ);
  osc.Render<true>(freqs, pw, shape, output, output.getSize());
}

PolyBlepOscillator* PolyBlepOscillator::create(float sr){
  return new PolyBlepOscillator(sr);
}

PolyBlepOscillator* PolyBlepOscillator::create(float freq, float sr){
  return new PolyBlepOscillator(freq, sr);
}

void PolyBlepOscillator::destroy(PolyBlepOscillator* osc){
  delete osc;
}
