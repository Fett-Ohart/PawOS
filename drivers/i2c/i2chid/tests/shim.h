/* Just enough of the kernel headers to run touchpad.c as an ordinary program */
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdio.h>
typedef unsigned char UCHAR, BOOLEAN; typedef unsigned short USHORT, *PUSHORT; typedef short SHORT;
typedef int32_t LONG; typedef uint32_t ULONG; typedef int64_t LONGLONG; typedef uint64_t ULONGLONG;
#define VOID void
typedef void *PVOID;
#define TRUE 1
#define FALSE 0
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define RtlZeroMemory(p, n) memset(p, 0, n)
