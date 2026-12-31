/* Gutenprint's settings for PawOS, in place of what its configure script writes */
#define VERSION "5.3.4"
#define PACKAGE "gutenprint"
#define PACKAGE_VERSION VERSION
#define PACKAGE_STRING "Gutenprint 5.3.4"
#define RELEASE_DATE "24 Jun 2022"
#define GUTENPRINT_RELEASE_VERSION "5.3"
#define GUTENPRINT_BASE_VERSION "5.3"
#define HAVE_LIMITS_H 1
#define HAVE_LOCALE_H 1
#define HAVE_STDARG_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_TIME_H 1
#define STDC_HEADERS 1
#ifndef _WIN32
#define HAVE_STRINGS_H 1
#define HAVE_UNISTD_H 1

#endif

#ifdef _WIN32
#include <string.h>
#include <time.h>
#define localtime_r(t, out) (*(out) = *localtime(t), (out))
#endif
