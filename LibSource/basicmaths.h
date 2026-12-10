#ifndef __basicmaths_h__
#define __basicmaths_h__

#include <stdlib.h>
#include <stdint.h>
#include "heap.h"

#define _USE_MATH_DEFINES
/* Definitions of useful mathematical constants
 * M_E        - e
 * M_LOG2E    - log2(e)
 * M_LOG10E   - log10(e)
 * M_LN2      - ln(2)
 * M_LN10     - ln(10)
 * M_PI       - pi
 * M_PI_2     - pi/2
 * M_PI_4     - pi/4
 * M_1_PI     - 1/pi
 * M_2_PI     - 2/pi
 * M_2_SQRTPI - 2/sqrt(pi)
 * M_SQRT2    - sqrt(2)
 * M_SQRT1_2  - 1/sqrt(2)
 */
#ifdef ARM_CORTEX
#include "arm_math.h" 
#endif //ARM_CORTEX

#ifdef __cplusplus
#include <cmath>
#include <algorithm>
using std::min;
using std::max;
using std::abs;
using std::clamp;
#else
#include <math.h>
#ifndef min
#define min(a,b) ((a)<(b)?(a):(b))
#endif
#ifndef max
#define max(a,b) ((a)>(b)?(a):(b))
#endif
#ifndef abs
#define abs(x) ((x)>0?(x):-(x))
#endif
#ifndef clamp
#define clamp(x, lo, hi) ((x)>(hi)?(hi):((x)<(lo)?(lo):(x)))
#endif
#endif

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

#ifdef ARM_CORTEX
#define malloc(x) pvPortMalloc(x)
#define calloc(x, y) pvPortCalloc(x, y)
#define free(x) vPortFree(x)
#define realloc(x, y) pvPortRealloc(x, y);
void* pvPortCalloc(size_t nmemb, size_t size);
void* pvPortRealloc(void *pv, size_t xWantedSize);
#endif

#ifdef __cplusplus
}
#endif

/* On Cortex-M, the C library's sin, cos, exp, exp2, exp10, pow, log, log2, log10 (float and double), sqrt (double)
 * and rand / srand are OWL's fast versions: fastmath.c defines them, linked ahead of the C library (openware-dsp.mk,
 * FASTMATH=yes, the default). */

#if defined(ARM_CORTEX) && !defined(FASTMATH_IMPLEMENTATION) && !defined(OWL_EXACT_MATH)
/* Inline definitions of the float functions fastmath.c defines, so that a call compiled with this header inlines
 * (GNU inline semantics: no out-of-line copy is emitted here; a call that is not inlined goes to fastmath.c's). */
#ifdef __cplusplus
extern "C" {
#endif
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
FASTMATH_INLINE int rand(void){ return (int)(arm_rand32() >> 1); }
#ifdef __cplusplus
}
#endif
#endif

#if defined(__APPLE__) && !defined(exp10f)
/* macOS libm only provides exp10 and exp10f as __exp10 and __exp10f */
#define exp10(x) __exp10(x)
#define exp10f(x) __exp10f(x)
#endif

#endif // __basicmaths_h__
