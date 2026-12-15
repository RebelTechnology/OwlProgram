#ifndef __Adaa_h__
#define __Adaa_h__

#include "basicmaths.h"
#include "SignalProcessor.h"

/**
 * A memoryless waveshaper with first-order antiderivative antialiasing
 * (ADAA; Parker, Zavalishin & Le Bivic 2016; Bilbao, Esqueda, Parker &
 * Valimaki 2017), for one of three curves:
 *
 * - TANH: f(x) = tanh(x), antiderivative log(cosh(x)), taken as
 *   |x| + log(1 + exp(-2|x|)) - log 2, which does not overflow.
 * - HARD_CLIP: f(x) = x within +-1, +-1 outside.
 * - LUT: a table of f at size evenly spaced points over [-range, range],
 *   linearly interpolated, and held at the end values outside. create()
 *   copies the table (or samples a function) and builds the antiderivative
 *   at the points, in double.
 *
 * ADAA replaces f(x[n]) by the mean of f over the segment from x[n-1] to
 * x[n], (F(x[n]) - F(x[n-1])) / (x[n] - x[n-1]) with F' = f: the curve
 * applied to the linear interpolation of the input and filtered by a
 * one-sample box, whose sinc response falls over the band where the
 * aliases of harmonics above Nyquist land. That mean is within the
 * curve's range. In the linear region it is (x[n] + x[n-1]) / 2: a
 * half-sample delay and a lowpass (|cos(pi f / fs)|: -0.5 dB at 5 kHz,
 * -2 dB at 10 kHz at 48 kHz). setAntialiasing(false) gives the plain curve, f(x[n]), with no
 * delay. Scale the input for drive; the mean of f(g x) over a segment is
 * the mean of f over the scaled segment, so drive and ADAA commute.
 *
 * The quotient is ill-conditioned when x[n] is close to x[n-1]. For TANH,
 * under EPSILON it falls back to f at the midpoint, (x[n] + x[n-1]) / 2,
 * whose error against the mean is |f''| EPSILON^2 / 24 at most; above it,
 * the quotient's float rounding is about 6e-8 / |x[n] - x[n-1]| (the log
 * terms are under log 2), so 6e-5 at worst. HARD_CLIP and LUT are
 * piecewise linear and integrate piece by piece instead of differencing a
 * global F: within one piece the mean is f at the midpoint, exactly;
 * across pieces each part is integrated from the breakpoint between them,
 * so no large offset cancels however short the step. They need no
 * EPSILON, and a midpoint would be wrong there: at a knee it is off the
 * mean by up to the change of slope times the step / 8.
 *
 * Cost per sample: TANH one expf, one log1pf and a division in blocks
 * (the previous sample's log term is carried; twice that one sample at a
 * time); HARD_CLIP a few compares, and a division across the knees; LUT
 * two indices, and a division across table points. On the host
 * (Tools/bench/AdaaBench.cpp, block 32, a 1 kHz sine at 0.5 and at 3):
 * TANH 17 to 19 ns a sample against 11 to 15 for tanhf; HARD_CLIP 2.6
 * against 0.7 plain; LUT (129 points) 7 to 8 against 3.6 plain. State:
 * the previous input. Single channel: give each
 * channel its own Adaa. Nothing is allocated outside create() (LUT only);
 * any memory placement.
 */
class Adaa : public SignalProcessor {
public:
  enum Curve {
    TANH,
    HARD_CLIP,
    LUT
  };
  static constexpr float EPSILON = 1e-3f;

  /** TANH or HARD_CLIP (LUT, which needs a table from create(), gives
   *  TANH) */
  Adaa(Curve curve = TANH) : curve(curve == LUT ? TANH : curve) {}

  Curve getCurve() const {
    return curve;
  }

  /** ADAA on (default) or off (the plain curve f(x[n])) */
  void setAntialiasing(bool on){
    adaa = on;
  }
  bool getAntialiasing() const {
    return adaa;
  }

  void reset(){
    x1 = 0.0f;
  }

  /** The static curve f(x) */
  float shape(float x) const {
    switch(curve){
    case TANH:
      return tanhf(x);
    case HARD_CLIP:
      return clip(x);
    default:
      return lut(x);
    }
  }

  /** The antiderivative F(x), F(0) = 0 for TANH and HARD_CLIP and
   *  F(-range) = 0 for LUT */
  float antiderivative(float x) const {
    switch(curve){
    case TANH:
      return logCosh(x);
    case HARD_CLIP: {
      float u = fabsf(x);
      return u <= 1.0f ? 0.5f * x * x : u - 0.5f;
    }
    default:
      return lutIntegral(x);
    }
  }

  /** The mean of f over the segment from b to a: what ADAA gives for
   *  x[n] = a, x[n-1] = b */
  float mean(float a, float b) const {
    switch(curve){
    case TANH:
      return meanTanh(a, b);
    case HARD_CLIP:
      return meanClip(a, b);
    default:
      return meanLut(a, b);
    }
  }

  float process(float x){
    float y = adaa ? mean(x, x1) : shape(x);
    x1 = x;
    return y;
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  void process(const float* input, float* output, size_t len){
    if(!adaa){
      if(len)
        x1 = input[len - 1];
      switch(curve){
      case TANH:
        for(size_t i = 0; i < len; ++i)
          output[i] = tanhf(input[i]);
        break;
      case HARD_CLIP:
        for(size_t i = 0; i < len; ++i)
          output[i] = clip(input[i]);
        break;
      default:
        for(size_t i = 0; i < len; ++i)
          output[i] = lut(input[i]);
        break;
      }
      return;
    }
    switch(curve){
    case TANH: {
      // meanTanh, with each sample's log term carried to the next
      float b = x1, lb = logTerm(b);
      for(size_t i = 0; i < len; ++i){
        float a = input[i], la = logTerm(a), d = a - b;
        output[i] = fabsf(d) < EPSILON ? tanhf(0.5f * (a + b))
          : ((fabsf(a) - fabsf(b)) + (la - lb)) / d;
        b = a;
        lb = la;
      }
      x1 = b;
      break;
    }
    case HARD_CLIP:
      run(input, output, len, [](const Adaa*, float a, float b){ return meanClip(a, b); });
      break;
    default:
      run(input, output, len, [](const Adaa* p, float a, float b){ return p->meanLut(a, b); });
      break;
    }
  }

  static float clip(float x){
    return x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;
  }

  // log cosh(x) = |x| + logTerm(x) - log 2
  static float logTerm(float x){
    return log1pf(expf(-2.0f * fabsf(x)));
  }

  static float logCosh(float x){
    return fabsf(x) + logTerm(x) - (float)M_LN2;
  }

  static float meanTanh(float a, float b){
    float d = a - b;
    if(fabsf(d) < EPSILON)
      return tanhf(0.5f * (a + b));
    // log 2 cancels; the |x| and log terms are differenced apart
    return ((fabsf(a) - fabsf(b)) + (logTerm(a) - logTerm(b))) / d;
  }

  static float meanClip(float a, float b){
    float lo = a < b ? a : b, hi = a < b ? b : a;
    if(hi <= -1.0f)
      return -1.0f;
    if(lo >= 1.0f)
      return 1.0f;
    if(lo >= -1.0f && hi <= 1.0f)
      return 0.5f * (a + b);
    // the integral over [lo, hi], piece by piece
    float m1 = lo > -1.0f ? lo : -1.0f, m2 = hi < 1.0f ? hi : 1.0f;
    float s = 0.5f * (m2 - m1) * (m2 + m1);
    if(lo < -1.0f)
      s -= -1.0f - lo;
    if(hi > 1.0f)
      s += hi - 1.0f;
    return s / (hi - lo);
  }

  float meanLut(float a, float b) const {
    float lo = a < b ? a : b, hi = a < b ? b : a;
    float ulo = position(lo), uhi = position(hi);
    int klo = segment(ulo), khi = segment(uhi);
    if(klo == khi)
      return lut(0.5f * (a + b));
    float s = upper(klo, ulo) + lower(khi, uhi);
    if(khi > klo + 1)
      s += F[khi] - F[klo + 1];
    // over the segment as the positions give it, which the pieces add up
    // to; the input step can differ from it by their rounding
    return s / ((uhi - ulo) * h);
  }

  /** TANH or HARD_CLIP */
  static Adaa* create(Curve curve = TANH){
    return new Adaa(curve);
  }

  /** LUT: f at size >= 2 evenly spaced points over [-range, range] */
  static Adaa* create(const float* table, size_t size, float range){
    Adaa* obj = new Adaa(TANH);
    obj->allocate(size, range);
    for(size_t i = 0; i < size; ++i)
      obj->f[i] = table[i];
    obj->integrate();
    return obj;
  }

  /** LUT: function sampled at size >= 2 evenly spaced points over [-range, range] */
  static Adaa* create(float (*function)(float), size_t size, float range){
    Adaa* obj = new Adaa(TANH);
    obj->allocate(size, range);
    for(size_t i = 0; i < size; ++i)
      obj->f[i] = function(obj->node(i));
    obj->integrate();
    return obj;
  }

  static void destroy(Adaa* obj){
    delete[] obj->f;
    delete[] obj->F;
    delete obj;
  }

private:
  Curve curve;
  bool adaa = true;
  float x1 = 0.0f;
  // LUT: values, antiderivative at the points, size, half-range, spacing
  float* f = NULL;
  float* F = NULL;
  int n = 0;
  float R = 0.0f, h = 0.0f, invh = 0.0f;

  template<class M>
  void run(const float* input, float* output, size_t len, M m){
    float b = x1;
    for(size_t i = 0; i < len; ++i){
      float a = input[i];
      output[i] = m(this, a, b);
      b = a;
    }
    x1 = b;
  }

  void allocate(size_t size, float range){
    curve = LUT;
    n = size < 2 ? 2 : (int)size;
    R = range;
    h = 2.0f * range / (n - 1);
    invh = 1.0f / h;
    f = new float[n];
    F = new float[n];
  }

  // exact for the linear interpolation: the trapezoid rule, in double
  void integrate(){
    double sum = 0.0;
    F[0] = 0.0f;
    for(int i = 1; i < n; ++i){
      sum += 0.5 * (double)h * ((double)f[i - 1] + (double)f[i]);
      F[i] = (float)sum;
    }
  }

  float node(size_t i) const {
    return -R + i * h;
  }

  // in table points from -range
  float position(float x) const {
    return (x + R) * invh;
  }

  // -1 below -range, n - 1 above range, else the point below
  int segment(float u) const {
    if(u < 0.0f)
      return -1;
    if(u >= (float)(n - 1))
      return n - 1;
    return (int)u;
  }

  float lut(float x) const {
    float u = position(x);
    int k = segment(u);
    if(k < 0)
      return f[0];
    if(k >= n - 1)
      return f[n - 1];
    return f[k] + (u - k) * (f[k + 1] - f[k]);
  }

  // the integral from point k (-range for k = -1) to position u, in piece k
  float lower(int k, float u) const {
    float s = (u - k) * h;
    if(k >= n - 1)
      return s * f[n - 1];
    return s * (f[k] + 0.5f * (u - k) * (f[k + 1] - f[k]));
  }

  // the integral from position u to point k + 1, in piece k
  float upper(int k, float u) const {
    float r = (k + 1 - u) * h;
    if(k < 0)
      return r * f[0];
    return r * (f[k + 1] - 0.5f * (k + 1 - u) * (f[k + 1] - f[k]));
  }

  float lutIntegral(float x) const {
    float u = position(x);
    int k = segment(u);
    if(k < 0)
      return -upper(-1, u);
    return F[k] + lower(k, u);
  }
};

#endif // __Adaa_h__
