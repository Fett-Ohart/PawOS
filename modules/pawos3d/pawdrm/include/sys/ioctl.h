/* pawdrm: Linux's numbers for ioctls, and the calls Mesa and libdrm need */
#pragma once
#include <sys/ioccom.h>
int ioctl(int fd, unsigned long request, ...);
static inline int getpagesize(void) { return 4096; }
#ifndef O_CLOEXEC
#define O_CLOEXEC 0x80 /* _O_NOINHERIT */
#endif
