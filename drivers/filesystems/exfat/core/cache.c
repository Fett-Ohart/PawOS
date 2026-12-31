/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Cache for blocks of the FAT and of directories
 *
 * A block never holds anything but the FAT or one directory cluster, so writing it back
 * can't touch file contents next to it.
 */

#include "exfat_core.h"

#define MAX_BLOCKS 1024

static u32 blk_hash(EXVOL *vol, u64 off)
{
    u32 x = (u32)(off / vol->bs);
    return (x ^ (x >> 8)) % EX_HASH;
}

static void lru_remove(EXVOL *vol, EXBLK *b)
{
    if (b->prev) b->prev->next = b->next; else vol->lru_head = b->next;
    if (b->next) b->next->prev = b->prev; else vol->lru_tail = b->prev;
}

static void lru_first(EXVOL *vol, EXBLK *b)
{
    b->prev = NULL;
    b->next = vol->lru_head;
    if (b->next) b->next->prev = b; else vol->lru_tail = b;
    vol->lru_head = b;
}

static EXBLK *blk_lookup(EXVOL *vol, u64 off)
{
    EXBLK *b;
    for (b = vol->hash[blk_hash(vol, off)]; b; b = b->hnext)
        if (b->off == off) return b;
    return NULL;
}

static void blk_remove(EXVOL *vol, EXBLK *b)
{
    EXBLK **p = &vol->hash[blk_hash(vol, b->off)];
    while (*p != b) p = &(*p)->hnext;
    *p = b->hnext;
    lru_remove(vol, b);
    if (b->dirty_hi) vol->ndirty--;
    vol->nblk--;
    os_free(b);
}

static EXBLK *blk_new(EXVOL *vol, u64 off, int is_fat, const u8 *data)
{
    EXBLK *b, *old, *prev;

    for (old = vol->lru_tail; old && vol->nblk >= MAX_BLOCKS; old = prev)
    {
        prev = old->prev;
        if (!old->refs && !old->dirty_hi) blk_remove(vol, old);
    }
    b = os_alloc(sizeof(*b) + vol->bs);
    if (!b) return NULL;
    memset(b, 0, sizeof(*b));
    b->data = (u8 *)(b + 1);
    b->off = off;
    b->is_fat = (u8)is_fat;
    memcpy(b->data, data, vol->bs);
    b->hnext = vol->hash[blk_hash(vol, off)];
    vol->hash[blk_hash(vol, off)] = b;
    lru_first(vol, b);
    vol->nblk++;
    return b;
}

/* "ahead" = how many bytes from "off" on belong to the same thing and may be read together */
int blk_get(EXVOL *vol, u64 off, int is_fat, u32 ahead, EXBLK **out)
{
    EXBLK *b = blk_lookup(vol, off);
    u8 *buf;
    u32 i, len;
    int err;

    if (b)
    {
        lru_remove(vol, b);
        lru_first(vol, b);
        b->refs++;
        *out = b;
        return EX_OK;
    }

    len = ahead - ahead % vol->bs;
    if (len > 65536) len = 65536;
    if (len < vol->bs) len = vol->bs;
    buf = os_alloc(len);
    if (!buf) return EX_NOMEM;
    err = os_read(vol, off, buf, len);
    if (err && len > vol->bs)
    {
        len = vol->bs;
        err = os_read(vol, off, buf, len);
    }
    if (!err)
    {
        /* the wanted one last, it can't be thrown out again by the others */
        for (i = len; i > 0 && !err; i -= vol->bs)
        {
            u64 o = off + i - vol->bs;
            if (blk_lookup(vol, o)) continue;
            b = blk_new(vol, o, is_fat, buf + i - vol->bs);
            if (!b && o == off) err = EX_NOMEM;
        }
    }
    os_free(buf);
    if (err) return err;
    b = blk_lookup(vol, off);
    b->refs++;
    *out = b;
    return EX_OK;
}

void blk_put(EXVOL *vol, EXBLK *b)
{
    (void)vol;
    b->refs--;
}

void blk_dirty(EXVOL *vol, EXBLK *b, u32 lo, u32 len)
{
    u32 hi = lo + len;
    if (!b->dirty_hi)
    {
        vol->ndirty++;
        b->dirty_lo = lo;
        b->dirty_hi = hi;
    }
    else
    {
        if (lo < b->dirty_lo) b->dirty_lo = lo;
        if (hi > b->dirty_hi) b->dirty_hi = hi;
    }
    vol->changed = 1;
}

/* These clusters are no directory any more: forget them, changes included */
void blk_drop(EXVOL *vol, u64 off, u64 len)
{
    EXBLK *b, *next;
    for (b = vol->lru_head; b; b = next)
    {
        next = b->next;
        if (b->off >= off && b->off < off + len && !b->is_fat) blk_remove(vol, b);
    }
}

/* Write the changed blocks of one kind, in the order they have on the disk */
int blk_write(EXVOL *vol, int fat)
{
    EXBLK *b, **list;
    u32 n = 0, i, gap;
    int err = EX_OK;

    if (!vol->ndirty) return EX_OK;
    list = os_alloc(vol->ndirty * sizeof(*list));
    if (!list) return EX_NOMEM;
    for (b = vol->lru_head; b; b = b->next)
        if (b->dirty_hi && b->is_fat == fat) list[n++] = b;

    for (gap = n / 2; gap; gap /= 2)
    {
        for (i = gap; i < n; i++)
        {
            u32 j = i;
            b = list[i];
            for (; j >= gap && list[j - gap]->off > b->off; j -= gap) list[j] = list[j - gap];
            list[j] = b;
        }
    }

    for (i = 0; i < n && !err; i++)
    {
        u32 lo, hi;
        b = list[i];
        lo = b->dirty_lo & ~(vol->sect - 1);
        hi = (b->dirty_hi + vol->sect - 1) & ~(vol->sect - 1);
        err = os_write(vol, b->off + lo, b->data + lo, hi - lo);
        if (!err)
        {
            b->dirty_lo = b->dirty_hi = 0;
            vol->ndirty--;
        }
    }
    os_free(list);
    return err;
}

void blk_free_all(EXVOL *vol)
{
    while (vol->lru_head) blk_remove(vol, vol->lru_head);
}
