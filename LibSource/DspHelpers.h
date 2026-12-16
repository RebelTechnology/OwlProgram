#ifndef __DspHelpers_h__
#define __DspHelpers_h__

#include <stdint.h>
#include "basicmaths.h"

// called per sample: must inline at -Os (native Release) as at -O3
#define DSP_HELPER_INLINE inline __attribute__((always_inline))

/**
 * Catmull-Rom (4-point, 3rd-order Hermite) weights of a read at fraction f
 * past delay base, for the samples at delays base - 1, base, base + 1, base + 2
 */
static DSP_HELPER_INLINE void hermiteWeights(float f, float* w){
  float f2 = f*f, f3 = f2*f;
  w[0] = 0.5f*(-f3 + 2*f2 - f);
  w[1] = 0.5f*(3*f3 - 5*f2 + 2);
  w[2] = 0.5f*(-3*f3 + 4*f2 + f);
  w[3] = 0.5f*(f3 - f2);
}

/** As hermiteWeights, 3rd-order Lagrange with nodes at -1, 0, 1, 2 */
static DSP_HELPER_INLINE void lagrange3Weights(float f, float* w){
  float fm1 = f - 1, fm2 = f - 2, fp1 = f + 1;
  float a = fm1*fm2, b = fp1*f;
  w[0] = -f*a*(1.0f/6);
  w[1] = fp1*a*0.5f;
  w[2] = -b*fm2*0.5f;
  w[3] = b*fm1*(1.0f/6);
}

/**
 * First-order low shelf {b0, b1, a1} (a1 with the CMSIS sign): gain gl at
 * DC, gh at Nyquist, the dB midpoint sqrt(gl gh) at the crossover whose
 * tan(pi fc / sr) is t
 */
static DSP_HELPER_INLINE void firstOrderLowShelf(float* c, float gl, float gh, float t){
  float g = gl / gh;
  float s = sqrtf(g);
  float norm = 1.0f / (t + s);
  c[0] = gh * (g * t + s) * norm;
  c[1] = gh * (g * t - s) * norm;
  c[2] = -(t - s) * norm;
}

/** Trial division: for setup, not per sample */
static inline bool isPrime(int32_t n){
  if(n < 2)
    return false;
  for(int32_t d = 2; d * d <= n; ++d)
    if(n % d == 0)
      return false;
  return true;
}

/**
 * Gains of a crossfade, at fade position t in (0, 1].
 *
 * | Law                | Outgoing, incoming | Use |
 * |--------------------|--------------------|-----|
 * | XFADE_EQUAL_POWER  | cos, sin (quarter period) | uncorrelated heads (jumps longer than the signal's correlation): constant power |
 * | XFADE_EQUAL_GAIN   | cos², sin² | correlated heads (small jumps): constant amplitude, smooth ends |
 * | XFADE_LINEAR       | 1 - t, t | as equal gain, with corners at the ends |
 */
enum CrossfadeLaw {
  XFADE_EQUAL_POWER,
  XFADE_EQUAL_GAIN,
  XFADE_LINEAR
};

/**
 * sin(pi/2 x) for x in [0, 1]: an odd polynomial to x^9, least-squares
 * fitted with p(1) = 1; error below 2e-7, sin^2 + cos^2 within 5e-7 of 1
 */
static DSP_HELPER_INLINE float quarterSine(float x){
  const float a1 = 1.57079625f, a3 = -0.645963311f, a5 = 0.0796882510f,
    a7 = -0.00467187958f, a9 = 0.000150646927f;
  float x2 = x*x;
  return x*(a1 + x2*(a3 + x2*(a5 + x2*(a7 + x2*a9))));
}

#endif // __DspHelpers_h__
