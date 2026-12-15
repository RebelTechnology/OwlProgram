#ifndef __QuadratureLFO_h__
#define __QuadratureLFO_h__

#include "basicmaths.h"
#include "SignalGenerator.h"
#include "ComplexFloatArray.h"

/**
 * A cheap quadrature sine LFO: a complex phasor (re = cos, im = sin, as
 * QuadratureSineOscillator) turned by a fixed rotation each sample, four
 * multiply-adds per sample and no sinf/cosf. The block generate()
 * renormalises the amplitude once per block, so float rounding cannot
 * make it grow or decay; the per-sample generate() renormalises every
 * sample and costs a little more.
 *
 * The rotation is kept as cos(w) - 1 = -2 sin^2(w/2) and sin(w), which
 * holds the frequency accurately down to very slow rates, where cos(w)
 * itself rounds to 1. The block generate() runs two phasors a sample apart,
 * each turned by 2w, so the two recurrences can overlap in the pipeline.
 */
class QuadratureLFO : public ComplexSignalGenerator {
private:
  float sr;
  float freq;
  float re, im;
  float c1; // cos(w) - 1
  float s1; // sin(w)
  float c2; // cos(2w) - 1
  float s2; // sin(2w)
  static void rotate(float& x, float& y, float c, float s){
    float r = x + (x * c - y * s);
    y = y + (y * c + x * s);
    x = r;
  }
  template<class Store>
  void run(size_t len, Store store){
    float pr = re, pi = im;
    float qr = re, qi = im;
    rotate(qr, qi, c1, s1);
    size_t i = 0;
    for(; i + 1 < len; i += 2){
      store(i, pr, pi);
      store(i + 1, qr, qi);
      rotate(pr, pi, c2, s2);
      rotate(qr, qi, c2, s2);
    }
    if(i < len){
      store(i, pr, pi);
      pr = qr;
      pi = qi;
    }
    re = pr;
    im = pi;
    normalise();
  }
public:
  QuadratureLFO(float sr = 48000): sr(sr), freq(0), re(1), im(0), c1(0), s1(0), c2(0), s2(0) {}
  void setSampleRate(float value){
    sr = value;
    setFrequency(freq);
  }
  float getSampleRate() const {
    return sr;
  }
  /** Frequency in Hz; a change keeps the current phase */
  void setFrequency(float hz){
    freq = hz;
    float w = 2 * float(M_PI) * hz / sr;
    float h = sinf(0.5f * w);
    c1 = -2.0f * h * h;
    s1 = sinf(w);
    c2 = -2.0f * s1 * s1;
    s2 = sinf(2 * w);
  }
  float getFrequency() const {
    return freq;
  }
  /** Phase in radians: the output becomes (cos(phase), sin(phase)) */
  void setPhase(float phase){
    re = cosf(phase);
    im = sinf(phase);
  }
  float getPhase() const {
    return atan2f(im, re);
  }
  void reset(){
    re = 1;
    im = 0;
  }
  /** One Newton step towards unit magnitude: exact to first order */
  void normalise(){
    float g = 1.5f - 0.5f * (re * re + im * im);
    re *= g;
    im *= g;
  }
  float getMagnitude() const {
    return sqrtf(re * re + im * im);
  }
  ComplexFloat getSample() const {
    return ComplexFloat(re, im);
  }
  ComplexFloat generate(){
    ComplexFloat out(re, im);
    rotate(re, im, c1, s1);
    normalise();
    return out;
  }
  void generate(ComplexFloatArray output){
    ComplexFloat* out = output.getData();
    run(output.getSize(), [out](size_t i, float x, float y){
      out[i].re = x;
      out[i].im = y;
    });
  }
  /** cos into one array, sin into the other, of the same length */
  void generate(FloatArray cosine, FloatArray sine){
    float* co = cosine.getData();
    float* si = sine.getData();
    run(min(cosine.getSize(), sine.getSize()), [co, si](size_t i, float x, float y){
      co[i] = x;
      si[i] = y;
    });
  }
  static QuadratureLFO* create(float sr){
    return new QuadratureLFO(sr);
  }
  static void destroy(QuadratureLFO* obj){
    delete obj;
  }
};

#endif /* __QuadratureLFO_h__ */
