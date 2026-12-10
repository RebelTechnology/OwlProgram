/* fastmath.c: OWL's fast maths in place of the C library's float maths functions, on Cortex-M.
 *
 * This file defines the C library's sinf, cosf, sincosf, expf, exp2f, exp10f, powf, logf, log2f, log10f and rand /
 * srand itself. openware-dsp.mk links its object ahead of the C library when FASTMATH=yes (the default), so every call
 * to them, from the patch, from every library and from the C library's own objects (newlib's j1f calls cosf),
 * resolves here, with or without -ffast-math; FASTMATH=no links the C library's own. It is compiled with -fno-builtin
 * and without link-time optimisation, which would drop a definition that only the C library's own objects call;
 * fastmath.h gives the same functions inline definitions, so calls compiled with it still inline. --gc-sections drops
 * the functions a patch does not call.
 *
 * sinf, cosf: CMSIS-DSP's table-based arm_sin_f32 / arm_cos_f32. expf, exp2f, exp10f, powf, logf, log2f, log10f: the
 * lookup-table versions in basicmaths.c, whose tables the firmware provides. rand / srand: arm_rand32 / arm_srand32,
 * in rand's range (0 .. RAND_MAX). The double-precision functions are the C library's. */
#ifdef ARM_CORTEX
#define FASTMATH_IMPLEMENTATION
#include <stdlib.h>
#include "fastmath.h"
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

int rand(void){ return (int)(arm_rand32() >> 1); } /* 0 .. 2^31-1, RAND_MAX */
void srand(unsigned int seed){ arm_srand32(seed); }
#endif
