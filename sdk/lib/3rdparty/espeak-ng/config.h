#define HAVE_MKSTEMP 0

#define USE_ASYNC 0
#define USE_KLATT 0
#define USE_LIBPCAUDIO 0
#define USE_LIBSONIC 0
#define USE_MBROLA 0
#define USE_SPEECHPLAYER 0

#define PACKAGE_VERSION "1.52.0"

/* PawOS */
#define strerror_r(e, b, n) strerror_s(b, n, e)
#ifndef _CRT_DECLARE_NONSTDC_NAMES
#define _CRT_DECLARE_NONSTDC_NAMES 1
#endif
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#define strcasecmp _stricmp
/* msvcrt.dll only hands out its streams through this function */
#include <stdio.h>
#undef stderr
#define stderr (__iob_func() + 2)
