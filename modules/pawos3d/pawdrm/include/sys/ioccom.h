/* pawdrm: Linux's way of numbering ioctls (the numbers are part of its public interface) */
#pragma once
#include <sys/types.h>
typedef int gid_t;
typedef int uid_t;
/* winsock has other things by these names */
#undef _IO
#undef _IOR
#undef _IOW
#undef _IOWR
#undef IOC_VOID
#undef IOC_OUT
#undef IOC_IN
#undef IOC_INOUT
#define _IOC_NRSHIFT 0
#define _IOC_TYPESHIFT 8
#define _IOC_SIZESHIFT 16
#define _IOC_DIRSHIFT 30
#define _IOC_NONE 0U
#define _IOC_WRITE 1U
#define _IOC_READ 2U
/* libdrm's drmCommandWrite and its kind give a direction that is in its place already (IOC_IN and so on), the others don't */
#define _IOC(dir, type, nr, size) (((unsigned)(dir) > 3 ? (unsigned)(dir) : (unsigned)(dir) << _IOC_DIRSHIFT) | ((unsigned)(size) << _IOC_SIZESHIFT) | \
                                   ((unsigned)(type) << _IOC_TYPESHIFT) | ((unsigned)(nr) << _IOC_NRSHIFT))
#define _IO(type, nr) _IOC(_IOC_NONE, type, nr, 0)
#define _IOR(type, nr, t) _IOC(_IOC_READ, type, nr, sizeof(t))
#define _IOW(type, nr, t) _IOC(_IOC_WRITE, type, nr, sizeof(t))
#define _IOWR(type, nr, t) _IOC(_IOC_READ | _IOC_WRITE, type, nr, sizeof(t))
#define IOC_VOID _IOC(_IOC_NONE, 0, 0, 0)
#define IOC_OUT _IOC(_IOC_READ, 0, 0, 0)
#define IOC_IN _IOC(_IOC_WRITE, 0, 0, 0)
#define IOC_INOUT (IOC_IN | IOC_OUT)
#define _IOC_NR(nr) ((nr) & 0xff)
