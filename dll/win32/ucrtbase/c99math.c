/*
 * PROJECT:     PawOS Universal C Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The small C99 math functions. The big ones are musl's, in the folder musl
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <float.h>
#include <errno.h>

#ifdef _MSC_VER
#pragma warning(disable:4163 4164)
#endif

double __cdecl trunc(double);
double __ucrt_musl_lgamma_r(double, int*);
float __ucrt_musl_lgammaf_r(float, int*);

double __cdecl lgamma(double x)
{
    int Sign;
    return __ucrt_musl_lgamma_r(x, &Sign);
}

float __cdecl lgammaf(float x)
{
    int Sign;
    return __ucrt_musl_lgammaf_r(x, &Sign);
}

static __inline double MakeNan(void)
{
    union { unsigned long long Bits; double Value; } u;
    u.Bits = 0x7ff8000000000000ULL;
    return u.Value;
}

double __cdecl nan(const char *Text)
{
    (void)Text;
    return MakeNan();
}

float __cdecl nanf(const char *Text)
{
    (void)Text;
    return (float)MakeNan();
}

/* fenv.h. A fenv_t is two unsigned longs: control and status */

#define EXCEPT_MASK 0x1f

int __cdecl fegetround(void)
{
    return _control87(0, 0) & _MCW_RC;
}

int __cdecl fesetround(int Round)
{
    if (Round & ~_MCW_RC)
        return 1;
    _controlfp(Round, _MCW_RC);
    return 0;
}

int __cdecl fetestexcept(int Except)
{
    return _statusfp() & Except & EXCEPT_MASK;
}

#if defined(_M_X64) || defined(__x86_64__)
#include <xmmintrin.h>

/* The flags lie in another order in the processor's register */
static void SetStatus(unsigned int Status)
{
    unsigned int Flags = 0;

    if (Status & _SW_INVALID) Flags |= _MM_EXCEPT_INVALID;
    if (Status & _SW_ZERODIVIDE) Flags |= _MM_EXCEPT_DIV_ZERO;
    if (Status & _SW_OVERFLOW) Flags |= _MM_EXCEPT_OVERFLOW;
    if (Status & _SW_UNDERFLOW) Flags |= _MM_EXCEPT_UNDERFLOW;
    if (Status & _SW_INEXACT) Flags |= _MM_EXCEPT_INEXACT;
    _mm_setcsr((_mm_getcsr() & ~_MM_EXCEPT_MASK) | Flags);
}
#else
/* _clearfp empties all flags, so the others get raised again */
static void SetStatus(unsigned int Status)
{
    static const double Pairs[5][2] =
    {
        { 2.0, 3.0 },       /* inexact */
        { 1e-300, 1e+300 }, /* underflow */
        { 1e+300, 1e-300 }, /* overflow */
        { 1.0, 0.0 },       /* divide by zero */
        { 0.0, 0.0 },       /* invalid */
    };
    unsigned int Control = _control87(0, 0);
    volatile double Left, Result;
    volatile double Right;
    int i;

    /* None of this may reach the program as an exception */
    _controlfp(_MCW_EM, _MCW_EM);
    _clearfp();
    for (i = 4; i >= 0; i--)
    {
        if (Status & (1 << i))
        {
            Left = Pairs[i][0];
            Right = Pairs[i][1];
            Result = Left / Right;
            (void)Result;
        }
    }
    _controlfp(Control, _MCW_EM);
}
#endif

int __cdecl feclearexcept(int Except)
{
    unsigned int Status = _statusfp() & EXCEPT_MASK;

    if (Status & Except)
        SetStatus(Status & ~Except);
    return 0;
}

int __cdecl fegetexceptflag(unsigned long *Flag, int Except)
{
    *Flag = _statusfp() & Except & EXCEPT_MASK;
    return 0;
}

int __cdecl fesetexceptflag(const unsigned long *Flag, int Except)
{
    unsigned int Status = _statusfp() & EXCEPT_MASK;

    Except &= EXCEPT_MASK;
    SetStatus((Status & ~Except) | (*Flag & Except));
    return 0;
}

int __cdecl fegetenv(unsigned long *Env)
{
    Env[0] = _control87(0, 0) & (_MCW_EM | _MCW_RC);
    Env[1] = _statusfp() & EXCEPT_MASK;
    return 0;
}

int __cdecl fesetenv(const unsigned long *Env)
{
    SetStatus(Env[1] & EXCEPT_MASK);
    _controlfp(Env[0], _MCW_EM | _MCW_RC);
    return 0;
}

int __cdecl feholdexcept(unsigned long *Env)
{
    fegetenv(Env);
    _clearfp();
    _controlfp(_MCW_EM, _MCW_EM);
    return 0;
}
