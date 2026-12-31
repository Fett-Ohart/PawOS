/*
 * PROJECT:     PawOS exFAT formatting and checking
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Checking a volume, and repairing what a pulled out stick leaves behind
 *
 * Careful by design: files are never guessed together. What can be repaired without losing
 * anything is (forgotten space, a file with two names after an interrupted rename, files that
 * end early); the rest is reported.
 */

#include "exdisk.h"

#define STEP 65536u
#define FAT_BLOCK 65536u

static uint32_t g16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t g32(const uint8_t *p) { return g16(p) | g16(p + 2) << 16; }
static uint64_t g64(const uint8_t *p) { return g32(p) | (uint64_t)g32(p + 4) << 32; }
static void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p64(uint8_t *p, uint64_t v) { int i; for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

typedef struct { uint32_t first; uint32_t nofat; uint32_t clusters; } DIR;

typedef struct
{
    EXDISK *d;
    EXDREPORT *r;
    int fix;
    uint64_t fat, heap;
    uint32_t nclu, csize, root;
    uint8_t *used;              /* what the files really have */
    uint8_t *start;             /* clusters some file begins with */
    uint8_t *fatbuf;
    uint64_t fatpos;            /* what fatbuf holds */
    uint64_t fat_len;
    DIR *todo;
    uint32_t ntodo, maxtodo;
    uint32_t bm_first, uc_first;
    uint64_t bm_size, uc_size;
} CK;

#define BIT(m, c) ((m)[(c) >> 3] >> ((c) & 7) & 1)
#define SET(m, c) ((m)[(c) >> 3] |= (uint8_t)(1 << ((c) & 7)))
#define GOOD(k, c) ((c) >= 2 && (c) - 2 < (k)->nclu)

static uint32_t sum32(uint32_t sum, const uint8_t *p, uint32_t len, int boot)
{
    uint32_t i;
    for (i = 0; i < len; i++)
    {
        if (boot && (i == 106 || i == 107 || i == 112)) continue;
        sum = ((sum << 31) | (sum >> 1)) + p[i];
    }
    return sum;
}

static uint32_t set_sum(const uint8_t *p, uint32_t len)
{
    uint32_t i, sum = 0;
    for (i = 0; i < len; i++)
        if (i != 2 && i != 3) sum = (((sum << 15) | (sum >> 1)) + p[i]) & 0xFFFF;
    return sum;
}

static int next(CK *k, uint32_t c, uint32_t *n)
{
    uint64_t pos = (uint64_t)c * 4, block = pos & ~(uint64_t)(FAT_BLOCK - 1);
    if (block != k->fatpos)
    {
        uint32_t len = k->fat_len - block < FAT_BLOCK ? (uint32_t)(k->fat_len - block) : FAT_BLOCK;
        k->fatpos = ~0ull;
        if (k->d->read(k->d->ctx, k->fat + block, k->fatbuf, len)) return EXD_IO;
        k->fatpos = block;
    }
    *n = g32(k->fatbuf + (pos - block));
    return EXD_OK;
}

/* Boot sector: 0 = good */
static int boot_ok(EXDISK *d, uint64_t base, uint8_t *buf, uint8_t *first)
{
    uint32_t i, sum = 0;
    for (i = 0; i < 12; i++)
    {
        if (d->read(d->ctx, base + (uint64_t)i * d->sect, buf, d->sect)) return EXD_IO;
        if (!i)
        {
            if (memcmp(buf + 3, "EXFAT   ", 8) || g16(buf + 510) != 0xAA55 || 1u << (buf[108] & 31) != d->sect) return EXD_NOTEXFAT;
            memcpy(first, buf, 512);
        }
        if (i < 11) sum = sum32(sum, buf, d->sect, !i);
        else if (g32(buf) != sum) return EXD_BROKEN;
    }
    return EXD_OK;
}

/* Follow a chain and mark its clusters. *have: how many belong together from the start on */
static int mark(CK *k, uint32_t first, int nofat, uint32_t want, uint32_t *have, int *crossed)
{
    uint32_t last = 0;
    uint32_t c = first, i;
    int err;

    *have = 0;
    *crossed = 0;
    for (i = 0; i < want; i++)
    {
        if (!GOOD(k, c)) break;
        if (BIT(k->used, c - 2)) { *crossed = 1; break; }
        SET(k->used, c - 2);
        (*have)++;
        last = c;
        if (nofat) c++;
        else
        {
            err = next(k, c, &c);
            if (err) return err;
        }
    }
    if (nofat || *crossed || !last || c == 0xFFFFFFFFu) return EXD_OK;

    /* The chain goes on behind the end of the file, or ends in nonsense: cut it there */
    k->r->tails++;
    if (k->fix)
    {
        uint64_t pos = (uint64_t)last * 4, at = pos & ~(uint64_t)(k->d->sect - 1);
        uint8_t *sec = k->fatbuf + (at & (FAT_BLOCK - 1));
        err = next(k, last, &c);        /* its block is in memory now */
        if (err) return err;
        memset(k->fatbuf + (pos & (FAT_BLOCK - 1)), 0xFF, 4);
        if (k->d->write(k->d->ctx, k->fat + at, sec, k->d->sect)) return EXD_IO;
        k->r->fixed++;
    }
    return EXD_OK;
}

static int push(CK *k, uint32_t first, uint32_t nofat, uint32_t clusters)
{
    if (k->ntodo == k->maxtodo)
    {
        uint32_t max = k->maxtodo ? k->maxtodo * 2 : 256;
        DIR *p = k->d->alloc(k->d->ctx, max * sizeof(DIR));
        if (!p) return EXD_NOMEM;
        if (k->todo)
        {
            memcpy(p, k->todo, k->ntodo * sizeof(DIR));
            k->d->free(k->d->ctx, k->todo);
        }
        k->todo = p;
        k->maxtodo = max;
    }
    k->todo[k->ntodo].first = first;
    k->todo[k->ntodo].nofat = nofat;
    k->todo[k->ntodo++].clusters = clusters;
    return EXD_OK;
}

/* One set of entries. Returns 1 if it changed, 2 if it has to go. */
static int file_set(CK *k, uint8_t *e, uint32_t count, int *err)
{
    uint8_t *s = e + 32;
    uint32_t first = g32(s + 20), want, have, attr = g16(e + 4), nofat = (s[1] & 2) != 0;
    uint64_t size = g64(s + 24), valid = g64(s + 8);
    int crossed, dir = (attr & 0x10) != 0, change = 0;

    if (dir) k->r->dirs++;
    else k->r->files++;
    if (!first && !size) return 0;
    if (size > (uint64_t)k->nclu * k->csize || !GOOD(k, first) || (dir && (!size || size % k->csize)))
    {
        k->r->damaged++;
        k->r->left++;
        return 0;
    }
    /* set aside without contents (size 0 with a cluster) isn't something we write */
    want = (uint32_t)((size + k->csize - 1) / k->csize);
    if (!want) want = 1;
    if (BIT(k->start, first - 2))
    {
        /* The same beginning as another file: renamed, then the stick was pulled */
        k->r->twins++;
        if (k->fix) { k->r->fixed++; return 2; }
        return 0;
    }
    *err = mark(k, first, (int)nofat, want, &have, &crossed);
    if (*err) return 0;
    if (have) SET(k->start, first - 2);
    if (crossed)
    {
        k->r->crossed++;
        k->r->left++;
        return 0;
    }
    if (have < want)
    {
        k->r->cut++;
        if (k->fix)
        {
            size = (uint64_t)have * k->csize;
            if (valid > size) valid = size;
            if (!have) { size = valid = 0; p16(s + 20, 0); p16(s + 22, 0); s[1] &= (uint8_t)~2; }
            p64(s + 24, size);
            p64(s + 8, valid);
            p16(e + 2, set_sum(e, count * 32));
            k->r->fixed++;
            change = 1;
        }
    }
    else if (valid > size)
    {
        k->r->damaged++;
        if (k->fix)
        {
            p64(s + 8, size);
            p16(e + 2, set_sum(e, count * 32));
            k->r->fixed++;
            change = 1;
        }
    }
    if (dir && have) *err = push(k, first, nofat, have);
    return change;
}

static int walk_dir(CK *k, DIR *dir, int is_root)
{
    uint32_t c = dir->first, i, pos = 0, len = k->csize, need = 0, got = 0;
    uint8_t *buf = k->d->alloc(k->d->ctx, len), set[32 * 19];
    uint64_t where[19];         /* on the drive, of each entry in the set */
    int err = EXD_OK, end = 0;

    if (!buf) return EXD_NOMEM;
    for (i = 0; i < dir->clusters && !end && !err; i++)
    {
        uint64_t base = k->heap + (uint64_t)(c - 2) * k->csize;
        if (!GOOD(k, c)) break;
        if (k->d->read(k->d->ctx, base, buf, len)) { err = EXD_IO; break; }
        for (pos = 0; pos < len && !err; pos += 32)
        {
            uint8_t *e = buf + pos, type = e[0];
            int todo = 0;

            if (need)
            {
                if ((got == 1 && type != 0xC0) || (got > 1 && (type & 0xC0) != 0xC0))
                {
                    /* set breaks off; look at this entry on its own again */
                    k->r->damaged++;
                    k->r->left++;
                    need = 0;
                }
                else
                {
                    memcpy(set + got * 32, e, 32);
                    where[got++] = base + pos;
                    if (got < need) continue;
                    if (set_sum(set, need * 32) != g16(set + 2))
                    {
                        k->r->damaged++;
                        k->r->left++;
                        need = 0;
                        continue;
                    }
                    todo = file_set(k, set, need, &err);
                    if (todo && !err)
                    {
                        uint32_t n;
                        if (todo == 2) for (n = 0; n < need; n++) set[n * 32] &= 0x7F;
                        /* entry by entry, inside their sectors */
                        for (n = 0; n < need && !err; n++)
                        {
                            uint8_t *sec = k->fatbuf;
                            uint64_t at = where[n] & ~(uint64_t)(k->d->sect - 1);
                            k->fatpos = ~0ull;
                            if (k->d->read(k->d->ctx, at, sec, k->d->sect)) err = EXD_IO;
                            memcpy(sec + (where[n] - at), set + n * 32, 32);
                            if (!err && k->d->write(k->d->ctx, at, sec, k->d->sect)) err = EXD_IO;
                        }
                    }
                    need = 0;
                    continue;
                }
            }
            if (!type) { end = 1; break; }
            if (type == 0x85)
            {
                need = 1u + e[1];
                got = 1;
                if (need < 3 || need > 19)
                {
                    k->r->damaged++;
                    k->r->left++;
                    need = 0;
                    continue;
                }
                memcpy(set, e, 32);
                where[0] = base + pos;
            }
            else if (is_root && type == 0x81 && !(e[1] & 1)) k->bm_first = g32(e + 20), k->bm_size = g64(e + 24);
            else if (is_root && type == 0x82) k->uc_first = g32(e + 20), k->uc_size = g64(e + 24);
        }
        if (dir->nofat) c++;
        else if (!err && i + 1 < dir->clusters) err = next(k, c, &c);
    }
    if (need) { k->r->damaged++; k->r->left++; }
    k->d->free(k->d->ctx, buf);
    return err;
}

static uint32_t chunks(uint64_t bytes, uint32_t csize) { return (uint32_t)((bytes + csize - 1) / csize); }

/* The bitmap on the drive against what we found */
static int compare_bitmap(CK *k)
{
    uint64_t left = k->bm_size, at = 0;
    uint32_t c = k->bm_first, i, n = chunks(k->bm_size, k->csize);
    uint8_t *buf = k->d->alloc(k->d->ctx, k->csize);
    int err = EXD_OK;

    if (!buf) return EXD_NOMEM;
    k->r->free_clu = 0;
    for (i = 0; i < n && !err; i++)
    {
        uint64_t base = k->heap + (uint64_t)(c - 2) * k->csize;
        uint32_t b, bytes = left < k->csize ? (uint32_t)left : k->csize;
        int change = 0;

        if (!GOOD(k, c)) { err = EXD_BROKEN; break; }
        if (k->d->read(k->d->ctx, base, buf, k->csize)) { err = EXD_IO; break; }
        for (b = 0; b < bytes; b++)
        {
            uint8_t real = k->used[at + b], bit, valid = 0xFF;
            uint64_t from = (at + b) * 8;
            if (from + 8 > k->nclu) valid = (uint8_t)((1u << (k->nclu - from)) - 1);
            for (bit = 0; bit < 8; bit++)
            {
                if (!(valid >> bit & 1)) continue;
                if (!(real >> bit & 1)) k->r->free_clu++;
                if ((buf[b] >> bit & 1) == (real >> bit & 1)) continue;
                if (real >> bit & 1) k->r->unmarked++;
                else k->r->lost++;
                change = 1;
            }
            buf[b] = (uint8_t)((buf[b] & ~valid) | (real & valid));
        }
        /* Only when every file is accounted for: space of an unclear one must not be given away */
        if (change && k->fix && !k->r->left)
        {
            if (k->d->write(k->d->ctx, base, buf, k->csize)) err = EXD_IO;
            k->r->fixed++;
        }
        at += bytes;
        left -= bytes;
        if (!err && i + 1 < n) err = next(k, c, &c);
    }
    k->d->free(k->d->ctx, buf);
    return err;
}

int exd_check(EXDISK *d, int fix, int only_if_dirty, EXDREPORT *r)
{
    uint8_t *buf, first[512];
    uint32_t have, i, done = 0;
    int err, err2, crossed;
    CK k;

    memset(r, 0, sizeof(*r));
    memset(&k, 0, sizeof(k));
    k.d = d;
    k.r = r;
    k.fix = fix;
    k.fatpos = ~0ull;
    buf = d->alloc(d->ctx, STEP);
    if (!buf) return EXD_NOMEM;
    k.fatbuf = d->alloc(d->ctx, FAT_BLOCK);
    if (!k.fatbuf) { err = EXD_NOMEM; goto out; }

    err = boot_ok(d, 0, buf, first);
    if (err && err != EXD_IO)
    {
        err2 = boot_ok(d, 12ull * d->sect, buf, first);
        if (err2) goto out;
        r->boot_bad = 1;
        err = EXD_OK;
        if (fix)
        {
            for (i = 12; i-- > 0 && !err; )
                if (d->read(d->ctx, (12ull + i) * d->sect, buf, d->sect) || d->write(d->ctx, (uint64_t)i * d->sect, buf, d->sect)) err = EXD_IO;
            r->fixed++;
        }
    }
    if (err) goto out;

    r->dirty = (g16(first + 106) & 2) != 0;
    k.fat = (uint64_t)g32(first + 80) * d->sect;
    k.fat_len = (uint64_t)g32(first + 84) * d->sect;
    k.heap = (uint64_t)g32(first + 88) * d->sect;
    k.nclu = g32(first + 92);
    k.root = g32(first + 96);
    if (first[109] > 25 || first[110] != 1) { err = EXD_BROKEN; goto out; }
    k.csize = d->sect << first[109];
    r->nclu = k.nclu;
    r->cluster = k.csize;
    if (k.csize > 32u << 20 || !k.nclu || k.heap + (uint64_t)k.nclu * k.csize > d->size || k.fat_len / 4 < (uint64_t)k.nclu + 2 || !GOOD(&k, k.root))
    {
        err = EXD_BROKEN;
        goto out;
    }
    if (only_if_dirty && !r->dirty && !r->boot_bad) goto out;

    k.used = d->alloc(d->ctx, k.nclu / 8 + 1);
    k.start = d->alloc(d->ctx, k.nclu / 8 + 1);
    if (!k.used || !k.start) { err = EXD_NOMEM; goto out; }
    memset(k.used, 0, k.nclu / 8 + 1);
    memset(k.start, 0, k.nclu / 8 + 1);

    /* The root directory has no size anywhere, its chain says where it ends */
    {
        DIR root;
        uint32_t c = k.root;
        root.first = k.root;
        root.nofat = 0;
        root.clusters = 0;
        while (GOOD(&k, c) && !BIT(k.used, c - 2))
        {
            SET(k.used, c - 2);
            root.clusters++;
            err = next(&k, c, &c);
            if (err) goto out;
        }
        if (c != 0xFFFFFFFFu) { r->damaged++; r->left++; }
        SET(k.start, k.root - 2);
        err = push(&k, root.first, 0, root.clusters);
    }
    while (!err && done < k.ntodo)
    {
        DIR now = k.todo[done];
        err = walk_dir(&k, &now, done == 0);
        if (!done && !err)
        {
            /* before any file further down claims their place */
            if (!GOOD(&k, k.bm_first) || k.bm_size < ((uint64_t)k.nclu + 7) / 8 || k.bm_size > (uint64_t)k.nclu * k.csize || !GOOD(&k, k.uc_first) || k.uc_size > 131072)
                err = EXD_BROKEN;
            else
            {
                k.bm_size = ((uint64_t)k.nclu + 7) / 8;
                err = mark(&k, k.bm_first, 0, chunks(k.bm_size, k.csize), &have, &crossed);
                if (!err && (crossed || have != chunks(k.bm_size, k.csize))) r->left++, r->damaged++;
                if (!err) err = mark(&k, k.uc_first, 0, chunks(k.uc_size, k.csize), &have, &crossed);
                if (!err && (crossed || have != chunks(k.uc_size, k.csize))) r->left++, r->damaged++;
            }
        }
        done++;
        if (!err && d->progress(d->ctx, (unsigned)(done * 95ull / k.ntodo))) err = EXD_STOPPED;
    }
    if (!err) err = compare_bitmap(&k);
    if (!err && fix)
    {
        if (d->flush(d->ctx)) err = EXD_IO;
        if (!err && r->dirty && !r->left)
        {
            if (d->read(d->ctx, 0, buf, d->sect)) err = EXD_IO;
            buf[106] &= (uint8_t)~2;
            if (!err && (d->write(d->ctx, 0, buf, d->sect) || d->flush(d->ctx))) err = EXD_IO;
        }
    }
    if (!err) d->progress(d->ctx, 100);
out:
    if (k.todo) d->free(d->ctx, k.todo);
    if (k.used) d->free(d->ctx, k.used);
    if (k.start) d->free(d->ctx, k.start);
    if (k.fatbuf) d->free(d->ctx, k.fatbuf);
    d->free(d->ctx, buf);
    return err;
}
