/* fastmath.c: OWL's fast maths in place of the C library's, on Cortex-M.
 *
 * This file defines the C library's sinf, expf, pow, ... itself. openware-dsp.mk links its object ahead of the C
 * library when FASTMATH=yes (the default), so every call to them, from the patch and from every library, resolves
 * here, and no header has to define macros over the C library's names. It is compiled with -fno-builtin, and with
 * link-time optimisation, so its functions inline into their callers. Link-time optimisation would drop a definition
 * only the C library's own objects call (newlib's j1f calls cosf), so the link marks each one as used (ld -u,
 * openware-dsp.mk). This does not
 * depend on -ffast-math: the substitution is the same with or without it. FASTMATH=no links the C library's own.
 *
 * sin, cos: CMSIS-DSP's table-based arm_sin_f32 / arm_cos_f32. exp, exp2, exp10, pow, log, log2, log10: the
 * lookup-table versions in basicmaths.c, whose tables the firmware provides. sqrt (double): the FPU's single-precision
 * square root. rand / srand: arm_rand32 / arm_srand32, in rand's range (0 .. RAND_MAX). The double-precision functions
 * compute in single precision: the Cortex-M4's FPU has no double precision. */
#ifdef ARM_CORTEX
#define FASTMATH_IMPLEMENTATION
#include <stdlib.h>
#include "basicmaths.h"
#include "arm_math.h"
/* newlib defines these as macros over log / logf */
#undef log2
#undef log2f

float sinf(float x){ return arm_sin_f32(x); }
float cosf(float x){ return arm_cos_f32(x); }
void sincosf(float x, float* s, float* c){ *s = arm_sin_f32(x); *c = arm_cos_f32(x); }
float expf(float x){ return fast_expf(x); }
float exp2f(float x){ return fast_exp2f(x); }
float exp10f(float x){ return fast_exp10f(x); }
float powf(float x, float y){ return fast_powf(x, y); }
float logf(float x){ return fast_logf(x); }
float log2f(float x){ return fast_log2f(x); }
float log10f(float x){ return fast_log10f(x); }

double sin(double x){ return arm_sin_f32((float)x); }
double cos(double x){ return arm_cos_f32((float)x); }
void sincos(double x, double* s, double* c){ *s = arm_sin_f32((float)x); *c = arm_cos_f32((float)x); }
double exp(double x){ return fast_expf((float)x); }
double exp2(double x){ return fast_exp2f((float)x); }
double exp10(double x){ return fast_exp10f((float)x); }
double pow(double x, double y){ return fast_powf((float)x, (float)y); }
double log(double x){ return fast_logf((float)x); }
double log2(double x){ return fast_log2f((float)x); }
double log10(double x){ return fast_log10f((float)x); }
double sqrt(double x){ return sqrtf((float)x); }

int rand(void){ return (int)(arm_rand32() >> 1); } /* 0 .. 2^31-1, RAND_MAX */
void srand(unsigned int seed){ arm_srand32(seed); }
#endif
