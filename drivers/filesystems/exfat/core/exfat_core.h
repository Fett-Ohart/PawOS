/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     On-disk format and file system logic, independent of the NT kernel
 * COPYRIGHT:   Based on fs/exfat of the Linux kernel,
 *              Copyright (C) 2012-2013 Samsung Electronics Co., Ltd.
 *              Changes for PawOS, 2026: ordered commits, extent lists, valid data length
 *
 * Nothing in here calls the kernel directly, so the same files are also built into the
 * test program in ../test and run on the build machine.
 * The caller serializes all calls for one volume.
 */

#ifndef _EXFAT_CORE_H_
#define _EXFAT_CORE_H_

#ifdef EXFAT_USERTEST
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int64_t s64;
#define PACKED __attribute__((packed))
#else
#include <ntifs.h>
typedef UINT8 u8; typedef UINT16 u16; typedef UINT32 u32; typedef UINT64 u64;
typedef INT64 s64;
#endif

/* Results */
#define EX_OK           0
#define EX_IO          -1   /* the device failed; the caller knows the exact status */
#define EX_NOMEM       -2
#define EX_NOTFOUND    -3
#define EX_NOSPACE     -4
#define EX_CORRUPT     -5
#define EX_NOTEXFAT    -6
#define EX_EXISTS      -7
#define EX_NAME        -8
#define EX_READONLY    -9
#define EX_NOTEMPTY   -10
#define EX_END        -11
#define EX_TOOBIG     -12

/* Entry types */
#define ENT_UNUSED      0x00
#define ENT_BITMAP      0x81
#define ENT_UPCASE      0x82
#define ENT_LABEL       0x83
#define ENT_FILE        0x85
#define ENT_STREAM      0xC0
#define ENT_NAME        0xC1
#define ENT_VENDOR_ALLOC 0xE1
#define ENT_INUSE       0x80
#define ENT_GAP         0x05    /* a deleted file entry, used to fill holes */

#define SF_ALLOC        0x01
#define SF_NOFATCHAIN   0x02

#define EXATTR_READONLY 0x01
#define EXATTR_HIDDEN   0x02
#define EXATTR_SYSTEM   0x04
#define EXATTR_DIR      0x10
#define EXATTR_ARCHIVE  0x20
#define EXATTR_MASK     0x37

#define EX_NAME_MAX     255
#define EX_NAMES_PER    15
#define EX_ENT_SIZE     32
#define EX_MAX_DIRENTS  8388608u
#define EX_FIRST_CLU    2u
#define EX_EOF_CLU      0xFFFFFFFFu
#define EX_BAD_CLU      0xFFFFFFF7u

#define VOLFLAG_ACTIVEFAT 0x0001
#define VOLFLAG_DIRTY     0x0002
#define VOLFLAG_FAILURE   0x0004

#pragma pack(push, 1)
typedef struct _EXBOOT
{
    u8  jump[3];
    u8  name[8];
    u8  zero[53];
    u64 part_offset;
    u64 vol_length;
    u32 fat_offset;
    u32 fat_length;
    u32 heap_offset;
    u32 clu_count;
    u32 root_clu;
    u32 serial;
    u16 revision;
    u16 flags;
    u8  sect_bits;
    u8  spc_bits;
    u8  num_fats;
    u8  drive;
    u8  percent;
    u8  reserved[7];
    u8  code[390];
    u16 signature;
} EXBOOT;

typedef union _EXENT
{
    u8 type;
    u8 raw[EX_ENT_SIZE];
    struct
    {
        u8 type, num_ext;
        u16 checksum, attr, res1;
        u32 ctime, mtime, atime;
        u8 ctime_cs, mtime_cs, ctz, mtz, atz;
        u8 res2[7];
    } file;
    struct
    {
        u8 type, flags, res1, name_len;
        u16 hash, res2;
        u64 valid;
        u32 res3, clu;
        u64 size;
    } stream;
    struct
    {
        u8 type, flags;
        u16 ch[EX_NAMES_PER];
    } name;
    struct
    {
        u8 type, len;
        u16 ch[11];
        u8 res[8];
    } label;
    struct
    {
        u8 type, flags;
        u8 res[18];
        u32 clu;
        u64 size;
    } alloc;                    /* bitmap, vendor allocation */
    struct
    {
        u8 type, res1[3];
        u32 checksum;
        u8 res2[12];
        u32 clu;
        u64 size;
    } upcase;
} EXENT;
#pragma pack(pop)

typedef struct _EXVOL EXVOL;
typedef struct _EXNODE EXNODE;
typedef struct _EXBLK EXBLK;

/* A piece of a file: file cluster "fclu" onwards lies at disk cluster "clu" */
typedef struct { u32 fclu, clu, len; } EXRUN;

/* An open file or directory */
struct _EXNODE
{
    EXVOL *vol;
    EXNODE *parent;             /* NULL for the root */
    u32 refs;                   /* children in memory and the caller's own reference */
    u32 entry;                  /* index of the file entry in the parent */
    u32 num_ents;               /* entries in the set */
    u16 attr;
    u64 ctime, mtime, atime;    /* NT times, UTC */
    u64 size;                   /* DataLength */
    u64 valid;                  /* ValidDataLength */
    u32 first;                  /* first cluster, 0 = none */
    u32 nclu;                   /* clusters allocated, may be more than size needs */
    u8 nofat;                   /* contiguous, FAT not used */
    u8 deleted;
    u8 is_root;
    u8 dirty;                   /* entry set on disk is older than this */
    EXNODE *dirty_next, **dirty_prev;
    EXRUN *runs;                /* known part of the cluster chain */
    u32 nruns, maxruns, run_clus;
    u32 free_hint;              /* directories: no free entry before this one */
    u32 scan_hint;              /* directories: see exfat_find */
    void *owner;                /* for the caller */
};

/* What a directory entry set says */
typedef struct _EXINFO
{
    u32 entry, num_ents;
    u16 attr;
    u64 ctime, mtime, atime;
    u64 size, valid;
    u32 first;
    u8 nofat;
    u8 name_len;                /* in characters */
    u16 name[EX_NAME_MAX + 1];
} EXINFO;

typedef struct { u32 clu, len; } EXFREE;

#define EX_HASH 256

struct _EXVOL
{
    void *dev;                  /* for the os_ functions */
    u32 sect, sect_bits;
    u32 csize, csize_bits;
    u64 vol_bytes, fat_off, heap_off;
    u32 fat_bytes;
    u32 nclu;                   /* clusters in the heap */
    u32 serial;
    u16 disk_flags;             /* flags as they are on the disk now */
    u8 percent;
    u8 readonly;
    u8 was_dirty;               /* not cleanly removed last time */
    signed char tz;             /* local time - UTC, in quarter hours */

    u8 *bitmap;                 /* bits of freed clusters stay set until the commit */
    u32 bitmap_bytes, bitmap_clu;
    u8 *bmdirty;                /* one bit per sector of the bitmap */
    u32 used;                   /* set bits */
    u32 pending;                /* of those, waiting to be freed */
    u32 alloc_hint;
    EXFREE *frees; u32 nfrees, maxfrees;
    u32 *cuts; u32 ncuts, maxcuts;  /* clusters whose FAT entry becomes "end" in the commit */

    u16 *upcase;                /* 65536 characters */

    u32 bs;                     /* size of a cached block */
    EXBLK *hash[EX_HASH];
    EXBLK *lru_head, *lru_tail;
    u32 nblk, ndirty;
    EXNODE *dirty_nodes;
    u8 changed;                 /* something needs a commit */
    u8 need_flush;              /* written directly, must be on the disk before the commit starts */

    EXNODE root;
    EXNODE *top;                /* the root in use: this one, or the caller's own copy */
};

/* Provided by the environment */
void *os_alloc(size_t bytes);
void os_free(void *p);
int os_read(EXVOL *vol, u64 off, void *buf, u32 len);
int os_write(EXVOL *vol, u64 off, const void *buf, u32 len);
int os_flush(EXVOL *vol);
void os_trim(EXVOL *vol, u64 off, u64 len);
void os_log(const char *fmt, ...);
u64 os_time(void);

/* volume.c */
int exfat_mount(EXVOL *vol, void *dev, u64 dev_bytes, int readonly);
void exfat_unmount(EXVOL *vol);         /* frees memory, writes nothing */
int exfat_begin(EXVOL *vol);            /* call before every change */
int exfat_commit(EXVOL *vol);           /* everything so far is safe on the disk */
int exfat_mark_clean(EXVOL *vol);       /* commit, and clear the "in use" mark */
u32 exfat_free_clusters(EXVOL *vol);
int exfat_get_label(EXVOL *vol, u16 *name, u8 *len);
int exfat_set_label(EXVOL *vol, const u16 *name, u8 len);
int exfat_check_boot(const u8 *sect0, u64 dev_bytes);
u32 exfat_boot_sum(u32 sum, const u8 *data, u32 len, int first);

/* cache.c */
struct _EXBLK
{
    u64 off;
    u32 refs;
    u32 dirty_lo, dirty_hi;     /* changed bytes, empty when hi == 0 */
    u8 is_fat;
    EXBLK *hnext, *prev, *next;
    u8 *data;
};
int blk_get(EXVOL *vol, u64 off, int is_fat, u32 ahead, EXBLK **out);
void blk_put(EXVOL *vol, EXBLK *b);
void blk_dirty(EXVOL *vol, EXBLK *b, u32 lo, u32 len);
void blk_drop(EXVOL *vol, u64 off, u64 len);
int blk_write(EXVOL *vol, int fat);
void blk_free_all(EXVOL *vol);

/* alloc.c */
int alloc_load(EXVOL *vol, u32 clu, u64 bytes);
int alloc_write(EXVOL *vol);
int alloc_finish_frees(EXVOL *vol);
int fat_get(EXVOL *vol, u32 clu, u32 *next);
int fat_set(EXVOL *vol, u32 clu, u32 next);
int free_later(EXVOL *vol, u32 clu, u32 len);
int node_load_runs(EXNODE *n, u32 upto);
int exfat_resize_alloc(EXNODE *n, u32 clusters);
/* where a byte of the file is; len = how much follows it without a jump */
int exfat_map(EXNODE *n, u64 off, u64 *disk, u64 *len);

static __inline u64 clu_to_off(EXVOL *v, u32 clu)
{
    return v->heap_off + ((u64)(clu - EX_FIRST_CLU) << v->csize_bits);
}
static __inline int clu_ok(EXVOL *v, u32 clu)
{
    return clu >= EX_FIRST_CLU && clu - EX_FIRST_CLU < v->nclu;
}
static __inline u32 size_to_clu(EXVOL *v, u64 size)
{
    return (u32)((size + v->csize - 1) >> v->csize_bits);
}

/* dir.c */
u16 exfat_up(EXVOL *vol, u16 c);
int exfat_name_ok(const u16 *name, u32 len);
int exfat_next(EXNODE *dir, u32 *index, EXINFO *info);
int exfat_find(EXNODE *dir, const u16 *name, u32 len, EXINFO *info);
void exfat_node_init(EXNODE *n, EXNODE *parent, const EXINFO *info);
void exfat_node_free(EXNODE *n);        /* memory only */
void exfat_touch(EXNODE *n);            /* entry must be written at the next commit */
int node_write_entry(EXNODE *n);
int exfat_create(EXNODE *dir, const u16 *name, u32 len, u16 attr, EXINFO *info);
int exfat_dir_empty(EXNODE *dir);
int exfat_delete(EXNODE *n);
/* "over" is the file being replaced, or NULL. It must not be the same file. */
int exfat_rename(EXNODE *n, EXNODE *dir, const u16 *name, u32 len, EXNODE *over);
int dir_add_slot(EXNODE *dir, u32 count, u32 *index);
int dir_rw(EXNODE *dir, u32 index, u32 count, EXENT *ents, int write);

#endif
