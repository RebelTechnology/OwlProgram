#ifndef __Governor_h__
#define __Governor_h__

#include "basicmaths.h"
#include "SignalProcessor.h"

/**
 * A feedback governor: a soft clipper, with an optional slow limiter before
 * it, to sit inside a feedback loop so that a loop gain above 1 (or freeze
 * with a gain of exactly 1 and rounding) stays bounded.
 *
 * The clipper is exactly linear up to the threshold T, bends over a
 * quadratic knee and holds at the ceiling C:
 *
 *   f(u) = u                          0 <= u <= T
 *   f(u) = u - (u - T)^2 / (2 w)      T < u <= T + w,   w = 2 (C - T)
 *   f(u) = C                          u > T + w
 *
 * odd in x (u = |x|), with a continuous slope (1 at T, 0 at T + w). C = T is
 * a hard clipper.
 *
 * Antialiasing: first-order antiderivative antialiasing (ADAA, Parker,
 * Zavalishin & Le Bivic 2016; Bilbao, Esqueda, Parker & Valimaki 2017),
 * which replaces f(x[n]) by the mean of f over the segment from x[n-1] to
 * x[n], (F(x[n]) - F(x[n-1])) / (x[n] - x[n-1]) with F' = f. That mean is
 * within +-C, and it is passive: a Nyquist square of any size averages to
 * nothing. But in the linear region it is (x[n] + x[n-1]) / 2, a half-sample
 * delay and a lowpass (-2 dB at 10 kHz) on every pass round the loop.
 *
 * So the Governor crossfades. With G' = g, the excess g(x) = x - f(x) that
 * is zero below the threshold, and b the crossfade:
 *
 *   y[n] = x[n] - (G(x[n]) - G(x[n-1])) / (x[n] - x[n-1])
 *               - (1 - b) (x[n] - x[n-1]) / 2
 *
 * At b = 0 this is plain ADAA of f; at b = 1 it is ADAA of the excess alone,
 * which leaves a signal below the threshold bit-exact, with no delay. b
 * ramps linearly to 0 over FADE_IN seconds whenever either sample is above
 * the threshold, and back to 1 over FADE_OUT seconds once both are below:
 * while the Governor clips, it is plain ADAA, bounded and passive; while it
 * does not, it is the identity. (ADAA of the excess alone never limits a
 * Nyquist square, and a loop with gain 2 then runs away into one.) The
 * ramps change b slowly, so the term they scale adds no aliasing to speak
 * of. During FADE_IN a fast step into saturation can overshoot C by up to
 * half the step; the output is limited to +-BOUND * C. Oversampling 2x
 * instead would cost two halfband filters per sample and colour the loop
 * below the threshold too. Without ADAA the output is f(x), within +-C.
 * For a sine at twice the ceiling, ADAA lowers the aliased energy from -29
 * to -35.6 dB of the harmonics at 4.99 kHz, and from -55.6 to -61.3 dB at
 * 1.76 kHz.
 *
 * The differences of G are taken in closed form when both samples lie in
 * the same piece of g, so there is no cancellation in float; across pieces,
 * a step under EPSILON falls back to g at the midpoint. G is piecewise
 * polynomial: no transcendental functions.
 *
 * The limiter (off by default) follows the input's peak with separate attack
 * and release time constants and scales the input by level / envelope when
 * the envelope exceeds the level, so that in a runaway loop the signal
 * settles near the level, below the threshold. With the default attack of 0
 * (the envelope jumps to every new peak) no sample leaves the limiter above
 * the level; a longer attack lets peaks through to the clipper. With a
 * level at or below T, a loop with gain above 1 then sustains a clean
 * signal rather than a clipped one.
 *
 * Cost per sample: below the threshold, in blocks, three compares; in the
 * knee about 12 mul and a division; the limiter adds 3 mul and a division.
 * On the host (Tools/bench/GovernorBench.cpp), 1.5 ns a sample below the
 * threshold and 8 ns driven into saturation, against 15 ns for tanhf.
 * State: the previous input, the crossfade and the envelope. Single
 * channel: give each line of an FDN its own Governor. Nothing is allocated
 * outside create(); any memory placement.
 */
class Governor : public SignalProcessor {
public:
  static constexpr float DEFAULT_THRESHOLD = 0.5f;
  static constexpr float DEFAULT_CEILING = 1.0f;
  static constexpr float DEFAULT_ATTACK = 0.0f;
  static constexpr float DEFAULT_RELEASE = 0.2f;
  static constexpr float EPSILON = 1e-3f;
  static constexpr float BOUND = 2.0f;
  static constexpr float FADE_IN = 0.0005f;
  static constexpr float FADE_OUT = 0.02f;

  Governor(float sr = 48000, float threshold = DEFAULT_THRESHOLD, float ceiling = DEFAULT_CEILING)
    : sr(sr) {
    setClipper(threshold, ceiling);
    setLimiter(0);
    fadeIn = 1.0f / max(FADE_IN * sr, 1.0f);
    fadeOut = 1.0f / max(FADE_OUT * sr, 1.0f);
    reset();
  }

  /**
   * Threshold T (linear up to it) and ceiling C (the largest output),
   * C >= T > 0; a ceiling below the threshold is raised to it.
   */
  void setClipper(float threshold, float ceiling){
    T = max(threshold, 0.0f);
    C = max(ceiling, T);
    w = 2.0f * (C - T);
    L = T + w;
    inv2w = w > 0.0f ? 0.5f / w : 0.0f;
    inv6w = w > 0.0f ? 1.0f / (6.0f * w) : 0.0f;
    gL = w * w / 6.0f;
  }
  float getThreshold() const {
    return T;
  }
  float getCeiling() const {
    return C;
  }

  /** ADAA on (default) or off (the clipper applied to each sample) */
  void setAntialiasing(bool on){
    adaa = on;
  }
  bool getAntialiasing() const {
    return adaa;
  }

  /**
   * The limiter's level (0 turns it off) and its attack and release time
   * constants in seconds.
   */
  void setLimiter(float level, float attack = DEFAULT_ATTACK, float release = DEFAULT_RELEASE){
    this->level = max(level, 0.0f);
    att = coefficient(attack);
    rel = coefficient(release);
  }
  float getLimiterLevel() const {
    return level;
  }
  /** The limiter's present gain, 1 when it is off or idle */
  float getGain() const {
    return level > 0.0f && env > level ? level / env : 1.0f;
  }

  void reset(){
    x1 = 0;
    env = 0;
    fade = 1;
  }

  /** The clipper's static curve f(x), without antialiasing or limiter */
  float clip(float x) const {
    float u = fabsf(x);
    float y;
    if(u <= T)
      return x;
    if(u <= L){
      float p = u - T;
      y = u - p * p * inv2w;
    }else{
      y = C;
    }
    return x < 0.0f ? -y : y;
  }

  float process(float x){
    if(level > 0.0f)
      x *= limit(x);
    float y;
    if(adaa){
      bool clipping = fabsf(x) > T || fabsf(x1) > T;
      fade = clipping ? max(fade - fadeIn, 0.0f) : min(fade + fadeOut, 1.0f);
      y = x - averageExcess(x, x1) - (1.0f - fade) * 0.5f * (x - x1);
      float b = BOUND * C;
      y = y > b ? b : y < -b ? -b : y;
    }else{
      y = clip(x);
    }
    x1 = x;
    return y;
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  void process(const float* input, float* output, size_t len){
    // the identity while nothing clips: what process(float) gives, faster
    bool idle = adaa && level == 0.0f;
    for(size_t i = 0; i < len; ++i){
      float x = input[i];
      if(idle && fade == 1.0f && fabsf(x) <= T && fabsf(x1) <= T){
        output[i] = x1 = x;
      }else{
        output[i] = process(x);
      }
    }
  }

  float getSampleRate() const {
    return sr;
  }

  static Governor* create(float sr, float threshold = DEFAULT_THRESHOLD,
                          float ceiling = DEFAULT_CEILING){
    return new Governor(sr, threshold, ceiling);
  }
  static void destroy(Governor* obj){
    delete obj;
  }

private:
  float sr;
  float T, C, w, L, inv2w, inv6w, gL;
  float level, att, rel;
  float fadeIn, fadeOut;
  float x1, env, fade;
  bool adaa = true;

  float coefficient(float seconds) const {
    return seconds > 0.0f ? 1.0f - expf(-1.0f / (seconds * sr)) : 1.0f;
  }

  float limit(float x){
    float a = fabsf(x);
    env += (a > env ? att : rel) * (a - env);
    return env > level ? level / env : 1.0f;
  }

  // g(u) for u = |x| >= 0
  float excessMagnitude(float u) const {
    if(u <= T)
      return 0.0f;
    if(u <= L){
      float p = u - T;
      return p * p * inv2w;
    }
    return u - C;
  }

  float excess(float x) const {
    return x < 0.0f ? -excessMagnitude(-x) : excessMagnitude(x);
  }

  // G(u) for u >= 0; G is even in x
  float antiderivative(float u) const {
    if(u <= T)
      return 0.0f;
    if(u <= L){
      float p = u - T;
      return p * p * p * inv6w;
    }
    float q = u - C;
    return 0.5f * q * q + gL * 0.25f;
  }

  // the mean of g over the segment from b to a
  float averageExcess(float a, float b) const {
    float ua = fabsf(a), ub = fabsf(b);
    if(ua <= T && ub <= T)
      return 0.0f;
    if((a < 0.0f) == (b < 0.0f)){
      float s = a < 0.0f ? -1.0f : 1.0f;
      if(ua > T && ua <= L && ub > T && ub <= L){
        float p = ua - T, q = ub - T;
        return s * (p * p + p * q + q * q) * inv6w;
      }
      if(ua > L && ub > L)
        return s * (0.5f * (ua + ub) - C);
    }
    float d = a - b;
    if(fabsf(d) < EPSILON)
      return excess(0.5f * (a + b));
    return (antiderivative(ua) - antiderivative(ub)) / d;
  }
};

#endif // __Governor_h__
