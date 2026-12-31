/* Newer mingw-w64 headers, used for the libraries, expect these two names */
#include <sys/stat.h>
#undef stat64
#undef stat64i32
int stat64(const char *n, struct _stat64 *s) { return _stat64(n, s); }
int stat64i32(const char *n, struct _stat64i32 *o)
{
    struct _stat64 s;
    if (_stat64(n, &s))
        return -1;
    o->st_dev = s.st_dev; o->st_ino = s.st_ino; o->st_mode = s.st_mode; o->st_nlink = s.st_nlink;
    o->st_uid = s.st_uid; o->st_gid = s.st_gid; o->st_rdev = s.st_rdev; o->st_size = (_off_t)s.st_size;
    o->st_atime = s.st_atime; o->st_mtime = s.st_mtime; o->st_ctime = s.st_ctime;
    return 0;
}
