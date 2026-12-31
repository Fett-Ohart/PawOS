/* PawOS: the few C functions libarchive and bzip2 expect that our C library doesn't export */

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
