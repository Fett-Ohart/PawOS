/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     sdk/lib/fslib/exfatlib on an image file, on the build machine
 *              disk_test format IMAGE SECTOR CLUSTER [label]  |  disk_test check IMAGE [fix]
 */
#define _FILE_OFFSET_BITS 64
#include "../../../../sdk/lib/fslib/exfatlib/exdisk.h"
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

static int fd;
static int rd(void *c, uint64_t o, void *b, uint32_t n) { return pread(fd, b, n, (off_t)o) != (ssize_t)n; }
static int wr(void *c, uint64_t o, const void *b, uint32_t n) { return pwrite(fd, b, n, (off_t)o) != (ssize_t)n; }
static int fl(void *c) { return 0; }
static void *al(void *c, size_t n) { return malloc(n); }
static void fr(void *c, void *p) { free(p); }
static int pr(void *c, unsigned p) { return 0; }

int main(int c, char **a)
{
    struct stat st;
    EXDISK d = { 0, 512, 0, rd, wr, fl, al, fr, pr };
    EXDREPORT r;
    uint16_t label[11];
    unsigned n = 0;
    int err;

    if (c < 3) return 2;
    fd = open(a[2], O_RDWR);
    if (fd < 0 || fstat(fd, &st)) return 2;
    d.size = (uint64_t)st.st_size;
    if (a[1][0] == 'f')
    {
        d.sect = (uint32_t)atoi(a[3]);
        if (c > 5) for (; a[5][n] && n < 11; n++) label[n] = (uint8_t)a[5][n];
        err = exd_format(&d, (uint32_t)atoi(a[4]), 1048576, 0x12345678, label, n, 0);
        if (err) printf("format: %d\n", err);
        return err;
    }
    if (c > 4) d.sect = (uint32_t)atoi(a[4]);
    err = exd_check(&d, c > 3 && a[3][0] == 'f', 0, &r);
    printf("check %d: files %u dirs %u damaged %u twins %u crossed %u cut %u tails %u lost %u unmarked %u fixed %u left %u free %u/%u dirty %d boot %d\n",
           err, r.files, r.dirs, r.damaged, r.twins, r.crossed, r.cut, r.tails, r.lost, r.unmarked, r.fixed, r.left, r.free_clu, r.nclu, r.dirty, r.boot_bad);
    return err || (!(c > 3 && a[3][0] == 'f') && r.damaged + r.twins + r.crossed + r.cut + r.tails + r.lost + r.unmarked + r.boot_bad);
}
