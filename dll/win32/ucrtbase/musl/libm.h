/*
 * PROJECT:     PawOS Universal C Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     What the math files of musl 1.2.5 need to build here
 * COPYRIGHT:   Copyright 2005-2020 Rich Felker, et al. (macros from musl's libm.h)
 *              Copyright 2026 Rune Paw
 *
 * The files beside this one are musl's, only their #include and weak_alias
 * lines are changed. They don't include the C library's math.h, whose macros
 * and inline functions have the same names. long double is a double here.
 */

#pragma once

#include <float.h>
#include <limits.h>
#include <stdint.h>

#ifdef _MSC_VER
#pragma warning(disable:4163 4164 4056 4305 4244 4756)
#pragma function(acos, exp, log, pow, sqrt, floor, fabs)
#endif

typedef double double_t;
typedef float float_t;
#undef FLT_EVAL_METHOD
#define FLT_EVAL_METHOD 0

/* What feclearexcept and fetestexcept say */
#define FE_INEXACT 0x01

#define hidden
#define predict_true(x) (x)
#define predict_false(x) (x)

double __cdecl acosh(double);       float __cdecl acoshf(float);
double __cdecl asinh(double);       float __cdecl asinhf(float);
double __cdecl atanh(double);       float __cdecl atanhf(float);
double __cdecl cbrt(double);        float __cdecl cbrtf(float);
double __cdecl erf(double);         float __cdecl erff(float);
double __cdecl erfc(double);        float __cdecl erfcf(float);
double __cdecl exp(double);         float __cdecl expf(float);
double __cdecl expm1(double);       float __cdecl expm1f(float);
double __cdecl fabs(double);
double __cdecl floor(double);       float __cdecl floorf(float);
double __cdecl log(double);         float __cdecl logf(float);
double __cdecl log1p(double);       float __cdecl log1pf(float);
double __cdecl logb(double);        float __cdecl logbf(float);
double __cdecl pow(double, double);
double __cdecl remquo(double, double, int*);
float __cdecl remquof(float, float, int*);
double __cdecl rint(double);        float __cdecl rintf(float);
double __cdecl round(double);       float __cdecl roundf(float);
double __cdecl tgamma(double);
double __cdecl sqrt(double);        float __cdecl sqrtf(float);
int __cdecl ilogb(double);          int __cdecl ilogbf(float);
int __cdecl feclearexcept(int);
int __cdecl fetestexcept(int);

#if defined(_M_IX86) || defined(__i386__)
/* The 32-bit library has only the double versions of these */
#define expf(x)     ((float)exp(x))
#define floorf(x)   ((float)floor(x))
#define logf(x)     ((float)log(x))
#define sqrtf(x)    ((float)sqrt(x))
#endif

/* The ones only these files use. crtmath has a few under musl's own names */
#define __sin       __ucrt_musl_sin
#define __cos       __ucrt_musl_cos
#define __sindf     __ucrt_musl_sindf
#define __cosdf     __ucrt_musl_cosdf
#define __lgamma_r  __ucrt_musl_lgamma_r
#define __lgammaf_r __ucrt_musl_lgammaf_r
double __sin(double, double, int);
double __cos(double, double);
float __sindf(double);
float __cosdf(double);
double __lgamma_r(double, int*);
float __lgammaf_r(float, int*);

static __inline uint32_t MuslBitsF(float f) { union { float f; uint32_t i; } u; u.f = f; return u.i; }
static __inline uint64_t MuslBits(double f) { union { double f; uint64_t i; } u; u.f = f; return u.i; }
static __inline float MuslFloat(uint32_t i) { union { float f; uint32_t i; } u; u.i = i; return u.f; }
static __inline double MuslDouble(uint64_t i) { union { double f; uint64_t i; } u; u.i = i; return u.f; }

/* crtmath has no fabsf in every build, so this one stays here */
static __inline float MuslFabsF(float f) { return MuslFloat(MuslBitsF(f) & 0x7fffffff); }
#undef fabsf
#define fabsf MuslFabsF

#define INFINITY MuslFloat(0x7f800000)
#undef NAN
#define NAN      MuslFloat(0x7fc00000)

#undef isnan
#undef isinf
#undef isfinite
#undef signbit
#define isnan(x) (sizeof(x) == sizeof(float) ? (MuslBitsF((float)(x)) & 0x7fffffff) > 0x7f800000 : \
                                               (MuslBits(x) & ~(1ULL << 63)) > 0x7ffULL << 52)
#define isinf(x) (sizeof(x) == sizeof(float) ? (MuslBitsF((float)(x)) & 0x7fffffff) == 0x7f800000 : \
                                               (MuslBits(x) & ~(1ULL << 63)) == 0x7ffULL << 52)
#define isfinite(x) (sizeof(x) == sizeof(float) ? (MuslBitsF((float)(x)) & 0x7fffffff) < 0x7f800000 : \
                                               (MuslBits(x) & ~(1ULL << 63)) < 0x7ffULL << 52)
#define signbit(x) (sizeof(x) == sizeof(float) ? (int)(MuslBitsF((float)(x)) >> 31) : (int)(MuslBits(x) >> 63))

#define FP_ILOGBNAN INT_MAX         /* UCRT's value */
#define FP_ILOGB0   (-INT_MAX - 1)

#define FORCE_EVAL(x) do { volatile double MuslForced = (x); (void)MuslForced; } while (0)

#define asuint(f)   MuslBitsF(f)
#define asfloat(i)  MuslFloat(i)
#define asuint64(f) MuslBits(f)
#define asdouble(i) MuslDouble(i)

#define EXTRACT_WORDS(hi,lo,d) do { uint64_t __u = asuint64(d); (hi) = __u >> 32; (lo) = (uint32_t)__u; } while (0)
#define GET_HIGH_WORD(hi,d) do { (hi) = asuint64(d) >> 32; } while (0)
#define GET_LOW_WORD(lo,d) do { (lo) = (uint32_t)asuint64(d); } while (0)
#define INSERT_WORDS(d,hi,lo) do { (d) = asdouble(((uint64_t)(hi) << 32) | (uint32_t)(lo)); } while (0)
#define SET_HIGH_WORD(d,hi) INSERT_WORDS(d, hi, (uint32_t)asuint64(d))
#define SET_LOW_WORD(d,lo) INSERT_WORDS(d, asuint64(d) >> 32, lo)
#define GET_FLOAT_WORD(w,d) do { (w) = asuint(d); } while (0)
#define SET_FLOAT_WORD(d,w) do { (d) = asfloat(w); } while (0)
