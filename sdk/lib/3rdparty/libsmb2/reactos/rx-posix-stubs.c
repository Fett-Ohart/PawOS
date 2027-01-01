/* POSIX stubs libsmb2's compat.h declares but does not implement on Win32. */

#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* libsmb2 takes the challenge and salt of a sign-in from random(). Those have
 * to be real random numbers: rand() can be guessed from the clock. */
BOOLEAN NTAPI SystemFunction036(PVOID buffer, ULONG length); /* RtlGenRandom */

void srandom(unsigned int seed)
{
    (void)seed;
}

int random(void)
{
    unsigned int value = 0;

    if (!SystemFunction036(&value, sizeof(value))) {
        /* Better no connection than one that only looks safe */
        ExitProcess(1);
    }
    return (int)(value & 0x7fffffff);
}

int getlogin_r(char *buf, size_t size)
{
    DWORD len = (DWORD)size;
    if (!buf || size == 0) {
        return -1;
    }
    if (!GetUserNameA(buf, &len)) {
        buf[0] = '\0';
        return -1;
    }
    return 0;
}
