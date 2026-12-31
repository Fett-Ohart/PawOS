/*
 * PROJECT:     PawOS exFAT formatting and checking
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The parts that don't know what system they run on (also built by test/run.sh on Linux)
 */

#ifndef _EXDISK_H_
#define _EXDISK_H_

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define EXD_UPCASE_COUNT 2918
#define EXD_UPCASE_SUM   0xE619D30Du
extern const uint16_t ExdUpcase[EXD_UPCASE_COUNT];

typedef struct
{
    void *ctx;
    uint32_t sect;              /* bytes in a sector */
    uint64_t size;              /* bytes in the volume */
    /* whole sectors only; 0 = went well */
    int (*read)(void *ctx, uint64_t off, void *buf, uint32_t len);
    int (*write)(void *ctx, uint64_t off, const void *buf, uint32_t len);
    int (*flush)(void *ctx);
    void *(*alloc)(void *ctx, size_t len);
    void (*free)(void *ctx, void *p);
    /* 0 to 100; anything but 0 back means "stop" */
    int (*progress)(void *ctx, unsigned percent);
} EXDISK;

enum { EXD_OK, EXD_IO, EXD_NOMEM, EXD_SIZE, EXD_CLUSTER, EXD_STOPPED, EXD_NOTEXFAT, EXD_BROKEN };

/* cluster: 0 = pick one. part_start: bytes in front of the volume on the drive. */
int exd_format(EXDISK *d, uint32_t cluster, uint64_t part_start, uint32_t serial,
               const uint16_t *label, unsigned label_len, int full);

typedef struct
{
    uint32_t files, dirs;
    uint32_t damaged;           /* entries that make no sense */
    uint32_t twins;             /* one file under two names, from an interrupted rename */
    uint32_t crossed;           /* files that claim the same place */
    uint32_t cut;               /* files that end early */
    uint32_t tails;             /* chains that go on behind the end of their file */
    uint32_t lost;              /* clusters marked as used that no file has */
    uint32_t unmarked;          /* clusters of files that were marked as free */
    uint32_t fixed;             /* changes made */
    uint32_t left;              /* what couldn't be repaired */
    int boot_bad;               /* start of the drive was damaged, the copy was good */
    int dirty;                  /* was not closed properly */
    uint32_t nclu, free_clu, cluster;
} EXDREPORT;

int exd_check(EXDISK *d, int fix, int only_if_dirty, EXDREPORT *r);

#endif
