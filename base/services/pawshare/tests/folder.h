/* PROJECT: PawOS sharing. LICENSE: GPL-2.0-or-later. PURPOSE: A Linux folder as the file side, for tests only */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <iconv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "../server.h"
#include "compat.h"
#include "md4.h"

typedef struct { int fd; DIR *dir; char path[4300]; int gone; } handle;
static const char *Folder;

static nts err(void) {
    switch (errno) {
    case ENOENT: return PS_NAME_NOT_FOUND; case EEXIST: return PS_NAME_COLLISION;
    case ENOTDIR: return PS_NOT_A_DIRECTORY; case EISDIR: return PS_IS_DIRECTORY;
    case ENOTEMPTY: return PS_NOT_EMPTY; case ENOSPC: return PS_DISK_FULL;
    case ENAMETOOLONG: case EILSEQ: case ELOOP: return PS_NAME_INVALID;
    default: return PS_ACCESS_DENIED;
    }
}
static int utf8(const uint16_t *n, unsigned l, char *out, size_t room) {
    int k = snprintf(out, room, "%s/", Folder); char *in = (char *)n, *o = out + k; size_t a = l * 2, b = room - k - 1;
    iconv_t c = iconv_open("UTF-8", "UTF-16LE"); size_t r = iconv(c, &in, &a, &o, &b); iconv_close(c); *o = 0;
    if (r == (size_t)-1 || strlen(out) != (size_t)(o - out)) { errno = EILSEQ; return -1; }
    for (o = out + k; *o; o++) if (*o == '\\') *o = '/';
    if (out[strlen(out) - 1] == '/') out[strlen(out) - 1] = 0;
    return 0;
}
static uint64_t when(struct timespec t) { return (t.tv_sec + 11644473600ull) * 10000000 + t.tv_nsec / 100; }
static void fill(const struct stat *t, ps_info *i) {
    memset(i, 0, sizeof(*i)); i->created = i->changed = when(t->st_ctim); i->written = when(t->st_mtim); i->accessed = when(t->st_atim);
    i->attributes = S_ISDIR(t->st_mode) ? 0x10 : 0x80; if (!S_ISDIR(t->st_mode)) { i->size = t->st_size; i->allocated = t->st_blocks * 512ull; }
    i->id = t->st_ino; i->links = t->st_nlink;
}
static nts f_open(void *me, void *sh, const uint16_t *n, unsigned l, uint32_t access, uint32_t attr, uint32_t share, uint32_t disp, uint32_t opt, void **file, uint32_t *action) {
    char p[4300]; struct stat t; int there, fd, how; handle *h;
    if (utf8(n, l, p, sizeof(p))) return err();
    there = !lstat(p, &t);
    if (there && !S_ISREG(t.st_mode) && !S_ISDIR(t.st_mode)) return PS_ACCESS_DENIED;
    if (there && disp == 2) return PS_NAME_COLLISION;
    if (!there && (disp == 1 || disp == 4)) return PS_NAME_NOT_FOUND;
    if (there && S_ISDIR(t.st_mode) && opt & 0x40) return PS_IS_DIRECTORY;
    if (there && !S_ISDIR(t.st_mode) && opt & 1) return PS_NOT_A_DIRECTORY;
    if (!there && opt & 1) { if (mkdir(p, 0755)) return err(); }
    how = (there && S_ISDIR(t.st_mode)) || (!there && opt & 1) ? O_RDONLY : access & 0x116 || !there || disp == 0 || disp > 3 ? O_RDWR : O_RDONLY;
    if (!there && !(opt & 1)) how |= O_CREAT;
    if (there && (disp == 0 || disp == 4 || disp == 5)) how |= O_TRUNC;
    fd = open(p, how | O_NOFOLLOW | O_CLOEXEC, 0644); if (fd < 0) return err();
    h = calloc(1, sizeof(*h)); h->fd = fd; strcpy(h->path, p); h->gone = !!(opt & 0x1000);
    *file = h; *action = there ? (how & O_TRUNC ? 3 : 1) : 2; return PS_OK;
}
static void f_close(void *me, void *file) { handle *h = file; if (h->gone && remove(h->path)) {} if (h->dir) closedir(h->dir); close(h->fd); free(h); }
static nts f_info(void *me, void *file, ps_info *i) { handle *h = file; struct stat t; if (fstat(h->fd, &t)) return err(); fill(&t, i); i->delete_pending = h->gone; return PS_OK; }
static nts f_read(void *me, void *file, uint64_t at, void *to, uint32_t *size) { ssize_t n = pread(((handle *)file)->fd, to, *size, at); if (n < 0) return err(); *size = n; return PS_OK; }
static nts f_write(void *me, void *file, uint64_t at, const void *from, uint32_t *size) { ssize_t n;
#ifdef PS_FUZZ
    if (at > 1 << 20) return PS_DISK_FULL;
#endif
    n = pwrite(((handle *)file)->fd, from, *size, at); if (n < 0) return err(); *size = n; return PS_OK; }
static nts f_flush(void *me, void *file) { return PS_OK; }
static nts f_set_size(void *me, void *file, uint64_t size) {
#ifdef PS_FUZZ
    if (size > 1 << 20) return PS_DISK_FULL;
#endif
    return ftruncate(((handle *)file)->fd, size) ? err() : PS_OK; }
static nts f_set_basic(void *me, void *file, const ps_info *i) { struct timespec t[2] = { { 0, UTIME_OMIT }, { 0, UTIME_OMIT } };
    if (i->written > 116444736000000000ull) { t[1].tv_sec = i->written / 10000000 - 11644473600ull; t[1].tv_nsec = i->written % 10000000 * 100; } return futimens(((handle *)file)->fd, t) ? err() : PS_OK; }
static nts f_set_delete(void *me, void *file, int yes) { handle *h = file; if (yes) { DIR *d = opendir(h->path); int n = 0; if (d) { while (readdir(d)) n++; closedir(d); if (n > 2) return PS_NOT_EMPTY; } } h->gone = yes; return PS_OK; }
static nts f_rename(void *me, void *file, void *sh, const uint16_t *n, unsigned l, int replace) { handle *h = file; char p[4300]; if (utf8(n, l, p, sizeof(p))) return err();
    if (!replace && !access(p, F_OK)) return PS_NAME_COLLISION; if (rename(h->path, p)) return err(); strcpy(h->path, p); return PS_OK; }
static nts f_lock(void *me, void *file, uint64_t at, uint64_t size, int ex, int un) { return PS_OK; }
static nts f_list(void *me, void *file, int restart, ps_entry *e) { handle *h = file; struct dirent *d; struct stat t; char *in, *out; size_t a, b; iconv_t c;
    if (!h->dir) h->dir = opendir(h->path); if (!h->dir) return err(); if (restart) rewinddir(h->dir);
    while ((d = readdir(h->dir))) { if (fstatat(dirfd(h->dir), d->d_name, &t, AT_SYMLINK_NOFOLLOW) || S_ISLNK(t.st_mode)) continue;
        in = d->d_name; out = (char *)e->name; a = strlen(in); b = 510; c = iconv_open("UTF-16LE", "UTF-8"); if (iconv(c, &in, &a, &out, &b) == (size_t)-1) { iconv_close(c); continue; } iconv_close(c);
        e->length = (out - (char *)e->name) / 2; fill(&t, &e->info); return PS_OK; }
    return PS_NO_MORE_FILES; }
static nts f_space(void *me, void *sh, uint64_t *total, uint64_t *fre) { struct statvfs v; if (statvfs(Folder, &v)) return err(); *total = (uint64_t)v.f_blocks * v.f_frsize; *fre = (uint64_t)v.f_bavail * v.f_frsize; return PS_OK; }
static int h_password(void *me, const uint16_t *u, unsigned l, uint8_t hash[16]) { static const char pw[] = "Moon#Glass1"; uint8_t w[64]; MD4_CTX c; unsigned i;
    if (l != 3 || (u[0] | 32) != 'p' || (u[1] | 32) != 'a' || (u[2] | 32) != 'w') return -1;
    for (i = 0; i < sizeof(pw) - 1; i++) { w[i * 2] = pw[i]; w[i * 2 + 1] = 0; } MD4Init(&c); MD4Update(&c, w, i * 2); MD4Final(hash, &c); return 0; }
static void h_signed_in(void *me, int good) { }
static int h_share(void *me, unsigned n, ps_share *s) { const char *t = n ? "ReadOnly" : "Family"; unsigned i; if (n > 1) return -1; memset(s, 0, sizeof(*s));
    for (i = 0; t[i]; i++) s->name[i] = t[i]; s->remark[0] = 'H'; s->remark[1] = 'i'; s->read_only = n; return 0; }
#define FILE_SIDE h_password, h_signed_in, h_share, f_open, f_close, f_info, f_read, f_write, f_flush, f_set_size, f_set_basic, f_set_delete, f_rename, f_lock, f_list, f_space
