/* PawOS: the few C functions libarchive and bzip2 expect that our C library doesn't export */

#include "config.h"
#include <stdint.h>
#include <stdlib.h>

#ifdef _MSC_VER
#pragma function(lldiv)
#endif

lldiv_t __cdecl lldiv(long long numer, long long denom)
{
    lldiv_t result;
    result.quot = numer / denom;
    result.rem = numer % denom;
    return result;
}

/* bzip2 calls this when it finds a bug in itself. Better to stop than to go on with bad data. */
void bz_internal_error(int errcode)
{
    abort();
}

errno_t __cdecl pawos_sopen_s(int *fd, const char *path, int flags, int share, int mode)
{
    *fd = _sopen(path, flags, share, mode);
    return *fd < 0 ? errno : 0;
}

errno_t __cdecl pawos_wsopen_s(int *fd, const wchar_t *path, int flags, int share, int mode)
{
    *fd = _wsopen(path, flags, share, mode);
    return *fd < 0 ? errno : 0;
}

#ifdef _MSC_VER
/* zstd uses these two, and unoptimized builds call them instead of putting them in place */
#ifndef __clang__
#pragma function(_byteswap_ulong, _byteswap_uint64)
#endif
unsigned long __cdecl _byteswap_ulong(unsigned long n)
{
    return (n >> 24) | ((n >> 8) & 0xFF00) | ((n << 8) & 0xFF0000) | (n << 24);
}

unsigned __int64 __cdecl _byteswap_uint64(unsigned __int64 n)
{
    return ((unsigned __int64)_byteswap_ulong((unsigned long)n) << 32) | _byteswap_ulong((unsigned long)(n >> 32));
}
#endif

#if defined(__clang__) && (defined(_M_IX86) || defined(__i386__))
/* What 32-bit clang calls for __builtin_mul_overflow() on 64-bit numbers */
long long __cdecl __mulodi4(long long a, long long b, int *overflow)
{
    *overflow = (a > 0 && b > 0 && a > INT64_MAX / b) ||
                (a < 0 && b > 0 && a < INT64_MIN / b) ||
                (a > 0 && b < 0 && b < INT64_MIN / a) ||
                (a < 0 && b < 0 && a < INT64_MAX / b);
    return (long long)((unsigned long long)a * (unsigned long long)b);
}
#endif
