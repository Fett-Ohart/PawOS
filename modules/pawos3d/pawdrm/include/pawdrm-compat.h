/* pawdrm: put in front of libdrm's files. What Linux's C library has and Windows's doesn't. None of it is used for real:
 * it belongs to the parts of libdrm that make device files, which PawOS doesn't have */
#pragma once
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <io.h>
#include <direct.h>
#include <stdint.h>
#include <stddef.h>
#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0
#endif
#define F_DUPFD_CLOEXEC 1030
#define fcntl(fd, command, ...) dup(fd)
#define major(d) ((int)(((unsigned)(d) >> 8) & 0xff))
#define minor(d) ((int)((unsigned)(d) & 0xff))
#define makedev(a, b) ((dev_t)(((a) << 8) | (b)))
#define mkdir(path, mode) _mkdir(path)
#define chown(path, user, group) 0
#define geteuid() 1
#define getuid() 1
#define readlink(path, buffer, size) (-1)
#define mknod(path, mode, dev) (-1)
#define lstat stat
#define S_ISVTX 0
#define _SC_PAGESIZE 0
#define sysconf(what) 4096
#ifndef S_IRGRP
#define S_IRGRP 0
#define S_IWGRP 0
#define S_IXGRP 0
#define S_IROTH 0
#define S_IWOTH 0
#define S_IXOTH 0
#endif
