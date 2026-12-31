/* pawanv: put in front of every file of Mesa when Intel's driver is built for PawOS. What Linux's C library has and
 * Windows's doesn't. The parts that use it (Intel's performance counters, a control pipe for measuring) look for files
 * under /sys that PawOS doesn't have, so it is enough that they find nothing */
#pragma once
#ifndef __ASSEMBLER__
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <io.h>
#include <errno.h>
#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0
#endif
#ifndef F_GETFL
#define F_GETFL 3
#define F_SETFL 4
#endif
#ifndef AT_FDCWD
#define AT_FDCWD (-100)
#endif
#ifndef S_ISLNK
#define S_ISLNK(mode) 0
#endif
#define major(d) ((int)(((unsigned)(d) >> 8) & 0xff))
#define minor(d) ((int)((unsigned)(d) & 0xff))
#define lstat(path, st) stat(path, st)
#define geteuid() 1
#define mkfifoat(dir, path, mode) (errno = ENOSYS, -1)
#define openat(dir, path, flags) (errno = ENOENT, -1)
#define fcntl(fd, command, ...) 0
#endif
