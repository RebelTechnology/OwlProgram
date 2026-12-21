#ifndef __basicmaths_h__
#define __basicmaths_h__

#include <stdlib.h>
#include <stdint.h>
#ifdef ARM_CORTEX
#include "heap.h" // the device's allocator (pvPortMalloc ...), which malloc maps to below
#endif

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



#ifdef __cplusplus
 extern "C" {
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

/* OWL's fast maths (owlmath.h): the fast functions, and on Cortex-M the C library's float functions in their place.
 * The macros below map the double-precision names to the fast float versions on Cortex-M, as OwlProgram has done. */
#include "owlmath.h"

#if defined(ARM_CORTEX) && !defined(OWL_EXACT_MATH)
#define sin(x) arm_sin_f32(x)
#define cos(x) arm_cos_f32(x)
#define sqrt(x) sqrtf(x)

#ifdef __FAST_MATH__ /* set by gcc option -ffast-math */
#define pow(x, y) fast_powf(x, y)
#define exp(x) fast_expf(x)
#define exp2(x) fast_exp2f(x)
#define exp10(x) fast_exp10f(x)
#ifdef log2
#undef log2 /* defined in math.h */
#endif
#define log(x) fast_logf(x)
#define log2(x) fast_log2f(x)
#define log10(x) fast_log10f(x)
#else /* __FAST_MATH__ */
#define exp10(x) powf(10, x)
#endif /* __FAST_MATH__ */
#endif /* ARM_CORTEX */

#if defined(__APPLE__) && !defined(exp10f)
/* macOS libm only provides exp10 and exp10f as __exp10 and __exp10f */
#define exp10(x) __exp10(x)
#define exp10f(x) __exp10f(x)
#endif

#endif // __basicmaths_h__
