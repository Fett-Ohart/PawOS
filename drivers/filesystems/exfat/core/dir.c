/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Directories: finding, adding, changing, removing and renaming files
 * COPYRIGHT:   Based on fs/exfat/dir.c, namei.c, inode.c, misc.c and nls.c of the Linux kernel,
 *              Copyright (C) 2012-2013 Samsung Electronics Co., Ltd.
 *
 * A new entry set never crosses a sector border if it fits into one sector (names up to 210
 * characters with 512-byte sectors). So changing it is a single sector write: after pulling
 * the stick either the old or the new entry is there, never half of each.
 */

#include "exfat_core.h"

#define MAX_SET 256

/* Times: NT counts 100 ns since 1601 in UTC, exFAT has local time and the distance to UTC */

#define TICKS_SEC 10000000ull
#define DAYS_1601_1980 138426u

static u64 time_from_disk(EXVOL *vol, u32 dos, u8 cs, u8 tz)
{
    static const u16 before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    u32 y = dos >> 25, m = (dos >> 21) & 15, d = (dos >> 16) & 31, days;
    s64 t;
    int off = vol->tz;

    if (m < 1 || m > 12 || !d) return 0;
    days = DAYS_1601_1980 + y * 365 + (y + 3) / 4 + before[m - 1] + (d - 1);
    if (m > 2 && !(y & 3) && y != 120) days++;
    if (y > 120) days--;        /* 2100 is no leap year */
    t = ((s64)days * 86400 + ((dos >> 11) & 31) * 3600 + ((dos >> 5) & 63) * 60 + (dos & 31) * 2) * (s64)TICKS_SEC;
    if (cs < 200) t += (s64)cs * 100000;
    if (tz & 0x80) off = (tz & 0x40) ? (int)(tz & 0x7F) - 128 : (tz & 0x7F);
    return (u64)(t - (s64)off * 900 * (s64)TICKS_SEC);
}

static void time_to_disk(EXVOL *vol, u64 nt, u32 *dos, u8 *cs, u8 *tz)
{
    static const u8 mdays[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    s64 t = (s64)nt + (s64)vol->tz * 900 * (s64)TICKS_SEC;
    s64 first = (s64)DAYS_1601_1980 * 86400 * (s64)TICKS_SEC;
    u32 days, sec, y, m, len;

    *tz = (u8)(0x80 | (vol->tz & 0x7F));
    if (t < first) t = first;
    days = (u32)((u64)t / (86400 * TICKS_SEC)) - DAYS_1601_1980;
    sec = (u32)((u64)t / TICKS_SEC % 86400);
    if (cs) *cs = (u8)((u64)t / 100000 % 200);
    for (y = 0; ; y++)
    {
        len = (!(y & 3) && y != 120) ? 366 : 365;
        if (days < len) break;
        days -= len;
    }
    if (y > 127)
    {
        *dos = (127u << 25) | (12 << 21) | (31 << 16) | (23 << 11) | (59 << 5) | 29;
        return;
    }
    for (m = 0; ; m++)
    {
        u32 md = mdays[m] + (m == 1 && len == 366);
        if (days < md) break;
        days -= md;
    }
    *dos = (y << 25) | ((m + 1) << 21) | ((days + 1) << 16) |
           ((sec / 3600) << 11) | ((sec / 60 % 60) << 5) | (sec % 60 / 2);
}

/* Names */

u16 exfat_up(EXVOL *vol, u16 c)
{
    return vol->upcase[c];
}

static u16 name_hash(EXVOL *vol, const u16 *name, u32 len)
{
    u16 h = 0;
    u32 i;
    for (i = 0; i < len; i++)
    {
        u16 c = exfat_up(vol, name[i]);
        h = (u16)((h << 15) | (h >> 1)) + (c & 0xFF);
        h = (u16)((h << 15) | (h >> 1)) + (c >> 8);
    }
    return h;
}

int exfat_name_ok(const u16 *name, u32 len)
{
    u32 i;
    if (!len || len > EX_NAME_MAX) return 0;
    for (i = 0; i < len; i++)
    {
        switch (name[i])
        {
            case '"': case '*': case '/': case ':': case '<':
            case '>': case '?': case '\\': case '|':
                return 0;
            default:
                if (name[i] < 0x20) return 0;
        }
    }
    if (len <= 2 && name[0] == '.' && name[len - 1] == '.') return 0;
    return 1;
}

static u16 set_sum(const EXENT *e, u32 count)
{
    u16 sum = 0;
    u32 i;
    const u8 *p = e->raw;
    for (i = 0; i < count * EX_ENT_SIZE; i++)
        if (i != 2 && i != 3) sum = (u16)((sum << 15) | (sum >> 1)) + p[i];
    return sum;
}

/* Reading and writing entries */

static u32 dir_total(EXNODE *dir)
{
    u64 n = ((u64)dir->nclu << dir->vol->csize_bits) / EX_ENT_SIZE;
    return n > EX_MAX_DIRENTS ? EX_MAX_DIRENTS : (u32)n;
}

typedef struct
{
    EXNODE *dir;
    EXBLK *b;
    u32 first, count;           /* entries in the block at hand */
} CURSOR;

static void cur_end(CURSOR *c)
{
    if (c->b) blk_put(c->dir->vol, c->b);
    c->b = NULL;
}

static int cur_get(CURSOR *c, u32 index, EXENT **e)
{
    EXVOL *vol = c->dir->vol;

    if (!c->b || index < c->first || index >= c->first + c->count)
    {
        u64 disk, len;
        int err;
        cur_end(c);
        if (index >= dir_total(c->dir)) return EX_END;
        c->count = vol->bs / EX_ENT_SIZE;
        c->first = index - index % c->count;
        err = exfat_map(c->dir, (u64)c->first * EX_ENT_SIZE, &disk, &len);
        if (!err) err = blk_get(vol, disk, 0, len > 65536 ? 65536 : (u32)len, &c->b);
        if (err)
        {
            c->b = NULL;
            return err;
        }
    }
    *e = (EXENT *)(c->b->data + (index - c->first) * EX_ENT_SIZE);
    return EX_OK;
}

int dir_rw(EXNODE *dir, u32 index, u32 count, EXENT *ents, int write)
{
    CURSOR c = { dir, NULL, 0, 0 };
    EXENT *e;
    int err = EX_OK;

    for (; count && !err; count--, index++, ents++)
    {
        err = cur_get(&c, index, &e);
        if (err) break;
        if (write)
        {
            *e = *ents;
            blk_dirty(dir->vol, c.b, (u32)((u8 *)e - c.b->data), EX_ENT_SIZE);
        }
        else *ents = *e;
    }
    cur_end(&c);
    return err;
}

/* Understand the set that starts at "index". Anything odd makes it invalid as a whole. */
static int parse_set(CURSOR *c, u32 index, EXINFO *info)
{
    EXVOL *vol = c->dir->vol;
    EXENT *e, first;
    u16 sum, want;
    u32 i, k, n, names;
    int err;

    err = cur_get(c, index, &e);
    if (err) return err;
    first = *e;
    n = first.file.num_ext + 1u;
    if (n < 3) return EX_CORRUPT;
    want = first.file.checksum;
    info->entry = index;
    info->num_ents = n;
    info->attr = first.file.attr & EXATTR_MASK;
    info->ctime = time_from_disk(vol, first.file.ctime, first.file.ctime_cs, first.file.ctz);
    info->mtime = time_from_disk(vol, first.file.mtime, first.file.mtime_cs, first.file.mtz);
    info->atime = time_from_disk(vol, first.file.atime, 0, first.file.atz);
    sum = set_sum(&first, 1);

    err = cur_get(c, index + 1, &e);
    if (err) return err == EX_END ? EX_CORRUPT : err;
    if (e->type != ENT_STREAM) return EX_CORRUPT;
    info->size = e->stream.size;
    info->valid = e->stream.valid;
    info->first = e->stream.clu;
    info->nofat = !!(e->stream.flags & SF_NOFATCHAIN);
    info->name_len = e->stream.name_len;
    names = (info->name_len + EX_NAMES_PER - 1) / EX_NAMES_PER;
    if (!names || n < 2 + names) return EX_CORRUPT;

    for (i = 1; i < n; i++)
    {
        const u8 *p;
        err = cur_get(c, index + i, &e);
        if (err) return err == EX_END ? EX_CORRUPT : err;
        for (p = e->raw, k = 0; k < EX_ENT_SIZE; k++) sum = (u16)((sum << 15) | (sum >> 1)) + p[k];
        if (i >= 2 && i < 2 + names)
        {
            if (e->type != ENT_NAME) return EX_CORRUPT;
            for (k = 0; k < EX_NAMES_PER; k++)
            {
                u32 pos = (i - 2) * EX_NAMES_PER + k;
                if (pos < info->name_len) info->name[pos] = e->name.ch[k];
            }
        }
        else if (i > 1 && (e->type & 0xC0) != 0xC0) return EX_CORRUPT;
    }
    info->name[info->name_len] = 0;
    if (sum != want)
    {
        os_log("exfat: wrong checksum of a directory entry (%x, %x)\n", c->dir->first, index);
        return EX_CORRUPT;
    }
    if (info->valid > info->size) return EX_CORRUPT;
    if (info->size)
    {
        if (((info->size - 1) >> vol->csize_bits) >= vol->nclu || !clu_ok(vol, info->first)) return EX_CORRUPT;
        if (info->nofat && info->first - EX_FIRST_CLU + (u64)size_to_clu(vol, info->size) > vol->nclu)
            return EX_CORRUPT;
    }
    else
    {
        info->first = 0;
        info->nofat = 0;
    }
    if (info->attr & EXATTR_DIR && (info->size & (vol->csize - 1))) return EX_CORRUPT;
    return EX_OK;
}

/* The next file at or behind *index. *index moves behind it. */
int exfat_next(EXNODE *dir, u32 *index, EXINFO *info)
{
    CURSOR c = { dir, NULL, 0, 0 };
    EXENT *e;
    u32 i = *index;
    int err;

    for (;; i++)
    {
        err = cur_get(&c, i, &e);
        if (err) break;
        if (e->type == ENT_UNUSED)
        {
            err = EX_END;
            break;
        }
        if (e->type != ENT_FILE) continue;
        err = parse_set(&c, i, info);
        if (err == EX_CORRUPT) continue;
        if (!err) i += info->num_ents;
        break;
    }
    cur_end(&c);
    *index = i;
    return err;
}

int exfat_find(EXNODE *dir, const u16 *name, u32 len, EXINFO *info)
{
    EXVOL *vol = dir->vol;
    CURSOR c = { dir, NULL, 0, 0 };
    EXENT *e;
    u32 i, k;
    u16 hash;
    int err;

    if (!len || len > EX_NAME_MAX) return EX_NOTFOUND;
    hash = name_hash(vol, name, len);
    for (i = 0; ; i++)
    {
        err = cur_get(&c, i, &e);
        if (err) break;
        if (e->type == ENT_UNUSED)
        {
            err = EX_END;
            break;
        }
        /* looking at the second entry is enough to skip nearly all others */
        if (e->type != ENT_STREAM || !i || e->stream.name_len != len || e->stream.hash != hash) continue;
        err = cur_get(&c, i - 1, &e);
        if (err) break;
        if (e->type != ENT_FILE) continue;
        err = parse_set(&c, i - 1, info);
        if (err == EX_CORRUPT) continue;
        if (err) break;
        for (k = 0; k < len; k++)
            if (exfat_up(vol, info->name[k]) != exfat_up(vol, name[k])) break;
        if (k == len) break;
    }
    cur_end(&c);
    return err == EX_END ? EX_NOTFOUND : err;
}

/* Files in memory */

void exfat_node_init(EXNODE *n, EXNODE *parent, const EXINFO *info)
{
    void *owner = n->owner;
    memset(n, 0, sizeof(*n));
    n->owner = owner;
    n->vol = parent->vol;
    n->parent = parent;
    n->entry = info->entry;
    n->num_ents = info->num_ents;
    n->attr = info->attr;
    n->ctime = info->ctime;
    n->mtime = info->mtime;
    n->atime = info->atime;
    n->size = info->size;
    n->valid = info->valid;
    n->first = info->first;
    n->nofat = info->nofat;
    n->nclu = size_to_clu(n->vol, info->size);
}

static void untouch(EXNODE *n)
{
    if (!n->dirty) return;
    *n->dirty_prev = n->dirty_next;
    if (n->dirty_next) n->dirty_next->dirty_prev = n->dirty_prev;
    n->dirty = 0;
}

void exfat_touch(EXNODE *n)
{
    if (!n->parent || n->deleted || n->dirty) return;
    n->dirty = 1;
    n->dirty_next = n->vol->dirty_nodes;
    n->dirty_prev = &n->vol->dirty_nodes;
    if (n->dirty_next) n->dirty_next->dirty_prev = &n->dirty_next;
    n->vol->dirty_nodes = n;
    n->vol->changed = 1;
}

void exfat_node_free(EXNODE *n)
{
    untouch(n);
    if (n->runs) os_free(n->runs);
    n->runs = NULL;
    n->nruns = n->maxruns = n->run_clus = 0;
}

static void fill_entry(EXNODE *n, EXENT *e)
{
    EXVOL *vol = n->vol;
    e[0].type = ENT_FILE;
    e[0].file.attr = n->attr & EXATTR_MASK;
    time_to_disk(vol, n->ctime, &e[0].file.ctime, &e[0].file.ctime_cs, &e[0].file.ctz);
    time_to_disk(vol, n->mtime, &e[0].file.mtime, &e[0].file.mtime_cs, &e[0].file.mtz);
    time_to_disk(vol, n->atime, &e[0].file.atime, NULL, &e[0].file.atz);
    e[1].type = ENT_STREAM;
    if (n->size)
    {
        e[1].stream.flags = SF_ALLOC | (n->nofat ? SF_NOFATCHAIN : 0);
        e[1].stream.clu = n->first;
        e[1].stream.size = n->size;
        e[1].stream.valid = n->valid < n->size ? n->valid : n->size;
    }
    else
    {
        e[1].stream.flags = SF_ALLOC;
        e[1].stream.clu = 0;
        e[1].stream.size = e[1].stream.valid = 0;
    }
}

/* Bring the entry on the disk up to date (in the cache, the commit writes it) */
int node_write_entry(EXNODE *n)
{
    EXENT *e;
    int err;

    if (!n->dirty) return EX_OK;
    e = os_alloc(MAX_SET * sizeof(EXENT));
    if (!e) return EX_NOMEM;
    err = dir_rw(n->parent, n->entry, n->num_ents, e, 0);
    if (!err && (e[0].type != ENT_FILE || e[1].type != ENT_STREAM || e[0].file.num_ext + 1u != n->num_ents))
        err = EX_CORRUPT;
    if (!err)
    {
        fill_entry(n, e);
        e[0].file.checksum = set_sum(e, n->num_ents);
        err = dir_rw(n->parent, n->entry, 2, e, 1);
    }
    os_free(e);
    if (!err) untouch(n);
    return err;
}

static void fill_name(EXVOL *vol, EXENT *e, const u16 *name, u32 len)
{
    u32 i, ents = (len + EX_NAMES_PER - 1) / EX_NAMES_PER;
    e[1].stream.name_len = (u8)len;
    e[1].stream.hash = name_hash(vol, name, len);
    memset(e + 2, 0, ents * sizeof(EXENT));
    for (i = 0; i < ents; i++) e[2 + i].type = ENT_NAME;
    for (i = 0; i < len; i++) e[2 + i / EX_NAMES_PER].name.ch[i % EX_NAMES_PER] = name[i];
}

static u32 ents_for(u32 len)
{
    return 2 + (len + EX_NAMES_PER - 1) / EX_NAMES_PER;
}

static int write_new_set(EXNODE *n, EXNODE *dir, u32 index, const u16 *name, u32 len)
{
    EXENT *e = os_alloc(MAX_SET * sizeof(EXENT));
    u32 count = ents_for(len);
    int err;

    if (!e) return EX_NOMEM;
    memset(e, 0, count * sizeof(EXENT));
    fill_entry(n, e);
    fill_name(n->vol, e, name, len);
    e[0].file.num_ext = (u8)(count - 1);
    e[0].file.checksum = set_sum(e, count);
    err = dir_rw(dir, index, count, e, 1);
    os_free(e);
    return err;
}

static int zero_cluster(EXVOL *vol, u32 clu)
{
    u32 len = vol->csize > 65536 ? 65536 : vol->csize, done;
    u8 *z = os_alloc(len);
    int err = EX_OK;

    if (!z) return EX_NOMEM;
    memset(z, 0, len);
    for (done = 0; done < vol->csize && !err; done += len)
        err = os_write(vol, clu_to_off(vol, clu) + done, z, len);
    os_free(z);
    vol->need_flush = 1;
    return err;
}

/* One more cluster for a directory. It is empty on the disk before anything points to it. */
static int dir_grow(EXNODE *dir)
{
    EXVOL *vol = dir->vol;
    EXRUN *r;
    int err;

    if (dir_total(dir) >= EX_MAX_DIRENTS) return EX_NOSPACE;
    err = exfat_resize_alloc(dir, dir->nclu + 1);
    if (err) return err;
    r = &dir->runs[dir->nruns - 1];
    err = zero_cluster(vol, r->clu + r->len - 1);
    if (err)
    {
        exfat_resize_alloc(dir, dir->nclu - 1);
        return err;
    }
    dir->size = dir->valid = (u64)dir->nclu << vol->csize_bits;
    exfat_touch(dir);
    return EX_OK;
}

static u32 fit(EXVOL *vol, u32 start, u32 count)
{
    u32 per = vol->sect / EX_ENT_SIZE, in = start % per;
    if (!in || in + count <= per) return start;
    return start - in + per;
}

/* Find room for a set of "count" entries */
int dir_add_slot(EXNODE *dir, u32 count, u32 *index)
{
    CURSOR c = { dir, NULL, 0, 0 };
    EXENT *e, gap;
    u32 i, run = EX_EOF_CLU, start, first_free = EX_EOF_CLU, unused = EX_EOF_CLU;
    int err;

    for (i = dir->free_hint; ; i++)
    {
        err = cur_get(&c, i, &e);
        if (err == EX_END || (!err && e->type == ENT_UNUSED)) break;
        if (err) goto out;
        if (e->type & ENT_INUSE)
        {
            run = EX_EOF_CLU;
            continue;
        }
        if (run == EX_EOF_CLU) run = i;
        if (first_free == EX_EOF_CLU) first_free = i;
        start = fit(dir->vol, run, count);
        if (start + count <= i + 1) goto found;
    }
    /* From here on nothing is used */
    unused = i;
    if (run == EX_EOF_CLU) run = i;
    if (first_free == EX_EOF_CLU) first_free = i;
    start = fit(dir->vol, run, count);
    cur_end(&c);
    while (start + count > dir_total(dir))
    {
        err = dir_grow(dir);
        if (err) goto out;
    }
    /* An unused entry means "nothing follows", so holes must look like deleted ones */
    memset(&gap, 0, sizeof(gap));
    gap.type = ENT_GAP;
    for (i = unused; i < start; i++)
    {
        err = dir_rw(dir, i, 1, &gap, 1);
        if (err) goto out;
    }
found:
    dir->free_hint = first_free == start ? start + count : first_free;
    *index = start;
    err = EX_OK;
out:
    cur_end(&c);
    return err;
}

/* Mark the entries as deleted; clusters that belong to entries we don't know go free too */
static int remove_set(EXNODE *dir, u32 index, u32 count)
{
    EXVOL *vol = dir->vol;
    CURSOR c = { dir, NULL, 0, 0 };
    EXENT *e;
    u32 i;
    int err = EX_OK;

    for (i = 0; i < count; i++)
    {
        err = cur_get(&c, index + i, &e);
        if (err) break;
        if (i >= 2 && e->type == ENT_VENDOR_ALLOC && (e->alloc.flags & SF_ALLOC) && e->alloc.size &&
            clu_ok(vol, e->alloc.clu) && ((e->alloc.size - 1) >> vol->csize_bits) < vol->nclu)
        {
            EXNODE tmp;
            memset(&tmp, 0, sizeof(tmp));
            tmp.vol = vol;
            tmp.deleted = 1;
            tmp.first = e->alloc.clu;
            tmp.nofat = !!(e->alloc.flags & SF_NOFATCHAIN);
            tmp.nclu = size_to_clu(vol, e->alloc.size);
            exfat_resize_alloc(&tmp, 0);
            exfat_node_free(&tmp);
        }
        e->type &= 0x7F;
        blk_dirty(vol, c.b, (u32)((u8 *)e - c.b->data), EX_ENT_SIZE);
    }
    cur_end(&c);
    if (index < dir->free_hint) dir->free_hint = index;
    return err;
}

int exfat_create(EXNODE *dir, const u16 *name, u32 len, u16 attr, EXINFO *info)
{
    EXVOL *vol = dir->vol;
    EXNODE n;
    u32 index;
    int err;

    if (!exfat_name_ok(name, len)) return EX_NAME;
    err = exfat_begin(vol);
    if (!err) err = dir_add_slot(dir, ents_for(len), &index);
    if (err) return err;

    memset(&n, 0, sizeof(n));
    n.vol = vol;
    n.deleted = 1;              /* it has no entry yet that a commit could update */
    n.attr = attr & EXATTR_MASK;
    n.ctime = n.mtime = n.atime = os_time();
    if (attr & EXATTR_DIR)
    {
        n.attr &= ~EXATTR_ARCHIVE;
        err = exfat_resize_alloc(&n, 1);
        if (!err) err = zero_cluster(vol, n.first);
        n.size = n.valid = vol->csize;
    }
    if (!err) err = write_new_set(&n, dir, index, name, len);
    if (err)
    {
        if (n.nclu) exfat_resize_alloc(&n, 0);
        exfat_node_free(&n);
        if (index < dir->free_hint) dir->free_hint = index;
        return err;
    }
    memset(info, 0, sizeof(*info));
    info->entry = index;
    info->num_ents = ents_for(len);
    info->attr = n.attr;
    info->ctime = n.ctime;
    info->mtime = n.mtime;
    info->atime = n.atime;
    info->size = n.size;
    info->valid = n.valid;
    info->first = n.first;
    info->nofat = n.nofat;
    info->name_len = (u8)len;
    memcpy(info->name, name, len * 2);
    exfat_node_free(&n);
    return EX_OK;
}

int exfat_dir_empty(EXNODE *dir)
{
    CURSOR c = { dir, NULL, 0, 0 };
    EXENT *e;
    u32 i;
    int err;

    for (i = 0; ; i++)
    {
        err = cur_get(&c, i, &e);
        if (err || e->type == ENT_UNUSED) break;
        /* damaged ones count as well: somebody may still want to rescue them */
        if (e->type == ENT_FILE)
        {
            err = EX_NOTEMPTY;
            break;
        }
    }
    cur_end(&c);
    return err == EX_END ? EX_OK : err;
}

int exfat_delete(EXNODE *n)
{
    int err;

    if (!n->parent || n->deleted) return EX_NOTFOUND;
    if (n->attr & EXATTR_DIR)
    {
        err = exfat_dir_empty(n);
        if (err) return err;
    }
    err = exfat_begin(n->vol);
    if (!err) err = remove_set(n->parent, n->entry, n->num_ents);
    if (err) return err;
    untouch(n);
    n->deleted = 1;
    n->size = n->valid = 0;
    return exfat_resize_alloc(n, 0);
}

/*
 * The new entry is on the disk before the old one goes away, so the file can't vanish.
 * Replacing a file changes that file's entry to point to the new contents: a single write.
 */
int exfat_rename(EXNODE *n, EXNODE *dir, const u16 *name, u32 len, EXNODE *over)
{
    EXVOL *vol = n->vol;
    EXNODE *old_dir = n->parent;
    u32 old_entry = n->entry, old_count = n->num_ents, count = ents_for(len), index;
    u64 a, b, l;
    int err;

    if (!n->parent || n->deleted) return EX_NOTFOUND;
    if (!exfat_name_ok(name, len)) return EX_NAME;
    err = exfat_begin(vol);
    if (err) return err;

    /* The old entry may stay on the disk for one more commit, so it has to be right too */
    err = node_write_entry(n);
    if (err) return err;

    if (!over && dir == old_dir && count == old_count)
    {
        err = write_new_set(n, dir, old_entry, name, len);
        if (!err) untouch(n);
        return err;
    }

    if (over && over->num_ents == count) index = over->entry;
    else
    {
        err = dir_add_slot(dir, count, &index);
        if (err) return err;
    }
    err = write_new_set(n, dir, index, name, len);
    if (err) return err;
    untouch(n);
    n->parent = dir;
    n->entry = index;
    n->num_ents = count;
    if (over)
    {
        if (over->entry != index)
        {
            err = exfat_commit(vol);
            if (!err) err = exfat_begin(vol);
            if (!err) err = remove_set(dir, over->entry, over->num_ents);
            if (err) return err;
        }
        untouch(over);
        over->deleted = 1;
        over->size = over->valid = 0;
        exfat_resize_alloc(over, 0);
    }
    /* Entries in the same block are written together anyway */
    err = exfat_map(dir, (u64)index * EX_ENT_SIZE, &a, &l);
    if (!err) err = exfat_map(old_dir, (u64)old_entry * EX_ENT_SIZE, &b, &l);
    if (!err && a / vol->bs != b / vol->bs)
    {
        err = exfat_commit(vol);
        if (!err) err = exfat_begin(vol);
    }
    if (!err) err = remove_set(old_dir, old_entry, old_count);
    return err;
}
