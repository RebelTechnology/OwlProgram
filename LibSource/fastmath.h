#ifndef __OpenWare_fastmath_h__
#define __OpenWare_fastmath_h__

/* OWL's fast maths: the fast functions, and on Cortex-M the C library's float maths functions in their place.
 *
 * On Cortex-M, fastmath.c defines the C library's sinf, cosf, sincosf, expf, exp2f, exp10f, powf, logf, log2f, log10f
 * and rand / srand with the fast versions, linked ahead of the C library (openware-dsp.mk, FASTMATH=yes, the default),
 * so every call to them resolves there. This header also gives them inline definitions, so that a call compiled with
 * it inlines (GNU inline semantics: no out-of-line copy is emitted here; a call that is not inlined goes to
 * fastmath.c's). The double-precision functions are the C library's: basicmaths.h maps their names to the fast float
 * versions with macros. */

#include <stdint.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif

#ifdef __cplusplus
extern "C" {
#endif

  float arm_sqrtf(float in);
  void arm_srand32(uint32_t s);
  uint32_t arm_rand32();

  // fast lookup-based exponentials
  float fast_powf(float x, float y);
  float fast_expf(float x);
  float fast_exp2f(float x);
  float fast_exp10f(float x);
  void fast_pow_set_table(const uint32_t* table, int size);

  // fast lookup-based logarithmics
  float fast_logf(float x);
  float fast_log2f(float x);
  float fast_log10f(float x);
  uint32_t fast_log2i(uint32_t x);
  void fast_log_set_table(const float* table, int size);

  // fast approximations
  float fast_atan2f(float a, float b);

  /** generate a random number between 0 and 1 */
  float randf();

  float fast_fmodf(float x, float y);

#if defined(ARM_CORTEX) && !defined(exp10f)
  /* GNU extensions newlib declares only with _GNU_SOURCE */
  float exp10f(float x);
  double exp10(double x);
#endif

#if defined(ARM_CORTEX) && !defined(FASTMATH_IMPLEMENTATION) && !defined(OWL_EXACT_MATH)
  float arm_sin_f32(float x);
  float arm_cos_f32(float x);
#define FASTMATH_INLINE extern inline __attribute__((gnu_inline, always_inline))
  FASTMATH_INLINE float sinf(float x){ return arm_sin_f32(x); }
  FASTMATH_INLINE float cosf(float x){ return arm_cos_f32(x); }
  FASTMATH_INLINE float expf(float x){ return fast_expf(x); }
  FASTMATH_INLINE float exp2f(float x){ return fast_exp2f(x); }
  FASTMATH_INLINE float exp10f(float x){ return fast_exp10f(x); }
  FASTMATH_INLINE float powf(float x, float y){ return fast_powf(x, y); }
  FASTMATH_INLINE float logf(float x){ return fast_logf(x); }
  FASTMATH_INLINE float log2f(float x){ return fast_log2f(x); }
  FASTMATH_INLINE float log10f(float x){ return fast_log10f(x); }
  FASTMATH_INLINE int rand(void){ return (int)(arm_rand32() >> 1); } /* 0 .. RAND_MAX */
#endif

#ifdef __cplusplus
}
#endif

#endif /* __OpenWare_fastmath_h__ */
