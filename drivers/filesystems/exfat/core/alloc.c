/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Allocation bitmap, FAT chains and the clusters of a file
 * COPYRIGHT:   Based on fs/exfat/balloc.c, fatent.c and cache.c of the Linux kernel,
 *              Copyright (C) 2012-2013 Samsung Electronics Co., Ltd.
 */

#include "exfat_core.h"

#define BIT_GET(v, i) ((v)->bitmap[(i) >> 3] & (1 << ((i) & 7)))

static void bits_set(EXVOL *vol, u32 clu, u32 len, int on)
{
    u32 i = clu - EX_FIRST_CLU, end = i + len, s;

    for (s = (i >> 3) >> vol->sect_bits; s <= ((end - 1) >> 3) >> vol->sect_bits; s++)
        vol->bmdirty[s >> 3] |= (u8)(1 << (s & 7));
    for (; i < end; i++)
    {
        if (!(i & 7) && end - i >= 8)
        {
            vol->bitmap[i >> 3] = on ? 0xFF : 0;
            i += 7;
        }
        else if (on) vol->bitmap[i >> 3] |= (u8)(1 << (i & 7));
        else vol->bitmap[i >> 3] &= (u8)~(1 << (i & 7));
    }
    vol->changed = 1;
}

int alloc_load(EXVOL *vol, u32 clu, u64 bytes)
{
    u32 need = (vol->nclu + 7) / 8, i, alloc, done, sectors;
    int err;

    if (bytes < need || !clu_ok(vol, clu)) return EX_CORRUPT;
    if (clu - EX_FIRST_CLU + (u64)size_to_clu(vol, need) > vol->nclu) return EX_CORRUPT;
    alloc = (need + vol->sect - 1) & ~(vol->sect - 1);
    sectors = alloc >> vol->sect_bits;
    vol->bitmap = os_alloc(alloc);
    vol->bmdirty = os_alloc((sectors + 7) / 8);
    if (!vol->bitmap || !vol->bmdirty) return EX_NOMEM;
    memset(vol->bmdirty, 0, (sectors + 7) / 8);
    vol->bitmap_bytes = alloc;
    vol->bitmap_clu = clu;

    /* The format tools always lay the bitmap out in one piece; make sure */
    if (need > vol->csize)
    {
        u32 c = clu, next;
        for (i = 1; i < size_to_clu(vol, need); i++, c = next)
        {
            err = fat_get(vol, c, &next);
            if (err) return err;
            if (next != c + 1) return EX_CORRUPT;
        }
    }
    for (done = 0; done < alloc; done += i)
    {
        i = alloc - done;
        if (i > 65536) i = 65536;
        err = os_read(vol, clu_to_off(vol, clu) + done, vol->bitmap + done, i);
        if (err) return err;
    }
    vol->used = 0;
    for (i = 0; i < vol->nclu; i++)
    {
        if (!(i & 7) && vol->nclu - i >= 8)
        {
            u8 x = vol->bitmap[i >> 3];
            x = (u8)(x - ((x >> 1) & 0x55));
            x = (u8)((x & 0x33) + ((x >> 2) & 0x33));
            vol->used += (x + (x >> 4)) & 0x0F;
            i += 7;
        }
        else if (BIT_GET(vol, i)) vol->used++;
    }
    return EX_OK;
}

int alloc_write(EXVOL *vol)
{
    u32 s, e, n = vol->bitmap_bytes >> vol->sect_bits, i;
    int err;

    for (s = 0; s < n; s = e)
    {
        if (!vol->bmdirty[s >> 3])
        {
            e = (s & ~7u) + 8;
            continue;
        }
        e = s + 1;
        if (!(vol->bmdirty[s >> 3] & (1 << (s & 7)))) continue;
        while (e < n && (vol->bmdirty[e >> 3] & (1 << (e & 7))) && (e - s) << vol->sect_bits < 65536) e++;
        err = os_write(vol, clu_to_off(vol, vol->bitmap_clu) + ((u64)s << vol->sect_bits),
                       vol->bitmap + ((size_t)s << vol->sect_bits), (e - s) << vol->sect_bits);
        if (err) return err;
        for (i = s; i < e; i++) vol->bmdirty[i >> 3] &= (u8)~(1 << (i & 7));
    }
    return EX_OK;
}

/* FAT entries */

static int fat_block(EXVOL *vol, u32 clu, EXBLK **b, u32 *pos)
{
    u32 off = clu * 4, start = off - off % vol->bs;
    *pos = off - start;
    return blk_get(vol, vol->fat_off + start, 1, vol->fat_bytes - start, b);
}

int fat_get(EXVOL *vol, u32 clu, u32 *next)
{
    EXBLK *b;
    u32 pos, i;
    int err;

    if (!clu_ok(vol, clu)) return EX_CORRUPT;
    for (i = 0; i < vol->ncuts; i++)
    {
        if (vol->cuts[i] == clu)
        {
            *next = EX_EOF_CLU;
            return EX_OK;
        }
    }
    err = fat_block(vol, clu, &b, &pos);
    if (err) return err;
    *next = *(u32 *)(b->data + pos);
    blk_put(vol, b);
    if (*next > EX_BAD_CLU) *next = EX_EOF_CLU;
    if (*next != EX_EOF_CLU && !clu_ok(vol, *next))
    {
        os_log("exfat: bad link %x behind cluster %x\n", *next, clu);
        return EX_CORRUPT;
    }
    return EX_OK;
}

int fat_set(EXVOL *vol, u32 clu, u32 next)
{
    EXBLK *b;
    u32 pos, i;
    int err;

    if (!clu_ok(vol, clu)) return EX_CORRUPT;
    err = fat_block(vol, clu, &b, &pos);
    if (err) return err;
    *(u32 *)(b->data + pos) = next;
    blk_dirty(vol, b, pos, 4);
    blk_put(vol, b);
    for (i = 0; i < vol->ncuts; i++)
    {
        if (vol->cuts[i] == clu)
        {
            vol->cuts[i] = vol->cuts[--vol->ncuts];
            break;
        }
    }
    return EX_OK;
}

/* Link a contiguous piece, and its last cluster to "next" */
static int fat_chain(EXVOL *vol, u32 clu, u32 len, u32 next)
{
    int err = EX_OK;
    for (; len > 1 && !err; clu++, len--) err = fat_set(vol, clu, clu + 1);
    return err ? err : fat_set(vol, clu, next);
}

/* Both kinds of "later" are done at the end of the commit, when nothing on the disk points
 * to these clusters any more. Until then nobody else gets them. */
static int grow_list(void **list, u32 *max, u32 used, u32 item)
{
    void *p;
    u32 n = *max ? *max * 2 : 64;
    if (used < *max) return EX_OK;
    p = os_alloc((size_t)n * item);
    if (!p) return EX_NOMEM;
    if (*list)
    {
        memcpy(p, *list, (size_t)used * item);
        os_free(*list);
    }
    *list = p;
    *max = n;
    return EX_OK;
}

int free_later(EXVOL *vol, u32 clu, u32 len)
{
    if (!len) return EX_OK;
    if (vol->nfrees && vol->frees[vol->nfrees - 1].clu + vol->frees[vol->nfrees - 1].len == clu)
        vol->frees[vol->nfrees - 1].len += len;
    else
    {
        /* Without memory these clusters stay marked as used. A check finds them again. */
        if (grow_list((void **)&vol->frees, &vol->maxfrees, vol->nfrees, sizeof(EXFREE)))
            return EX_NOMEM;
        vol->frees[vol->nfrees].clu = clu;
        vol->frees[vol->nfrees++].len = len;
    }
    vol->pending += len;
    vol->changed = 1;
    return EX_OK;
}

static int cut_later(EXVOL *vol, u32 clu)
{
    if (grow_list((void **)&vol->cuts, &vol->maxcuts, vol->ncuts, sizeof(u32))) return EX_NOMEM;
    vol->cuts[vol->ncuts++] = clu;
    vol->changed = 1;
    return EX_OK;
}

int alloc_finish_frees(EXVOL *vol)
{
    u32 i;
    int err;

    while (vol->ncuts)
    {
        /* takes itself off the list */
        err = fat_set(vol, vol->cuts[vol->ncuts - 1], EX_EOF_CLU);
        if (err) return err;
    }
    for (i = 0; i < vol->nfrees; i++)
    {
        bits_set(vol, vol->frees[i].clu, vol->frees[i].len, 0);
        vol->used -= vol->frees[i].len;
        os_trim(vol, clu_to_off(vol, vol->frees[i].clu), (u64)vol->frees[i].len << vol->csize_bits);
    }
    vol->nfrees = 0;
    vol->pending = 0;
    return EX_OK;
}

/* Finding free clusters */

static u32 free_run(EXVOL *vol, u32 i, u32 want)
{
    u32 n = 0;
    while (n < want && i + n < vol->nclu)
    {
        if (!((i + n) & 7) && !vol->bitmap[(i + n) >> 3]) n += 8;
        else if (!BIT_GET(vol, i + n)) n++;
        else break;
    }
    if (n > want) n = want;
    if (n > vol->nclu - i) n = vol->nclu - i;
    return n;
}

static int find_free(EXVOL *vol, u32 near, u32 want, u32 *clu, u32 *len)
{
    u32 best = 0, best_len = 0, i, n, pass, end;

    /* right behind the file's last piece */
    if (near && clu_ok(vol, near))
    {
        n = free_run(vol, near - EX_FIRST_CLU, want);
        if (n)
        {
            *clu = near;
            *len = n;
            return EX_OK;
        }
    }
    i = vol->alloc_hint < vol->nclu ? vol->alloc_hint : 0;
    end = vol->nclu;
    for (pass = 0; pass < 2; pass++)
    {
        while (i < end)
        {
            if (!(i & 7) && vol->bitmap[i >> 3] == 0xFF)
            {
                i += 8;
                continue;
            }
            n = free_run(vol, i, want);
            if (n > best_len)
            {
                best = i;
                best_len = n;
                if (n == want) goto found;
            }
            i += n + 1;
        }
        end = vol->alloc_hint < vol->nclu ? vol->alloc_hint : 0;
        i = 0;
    }
    if (!best_len) return EX_NOSPACE;
found:
    *clu = best + EX_FIRST_CLU;
    *len = best_len;
    return EX_OK;
}

/* The clusters of a file */

static int run_add(EXNODE *n, u32 clu, u32 len)
{
    EXRUN *r = n->nruns ? &n->runs[n->nruns - 1] : NULL;
    if (r && r->clu + r->len == clu) r->len += len;
    else
    {
        if (grow_list((void **)&n->runs, &n->maxruns, n->nruns, sizeof(EXRUN))) return EX_NOMEM;
        r = &n->runs[n->nruns++];
        r->fclu = n->run_clus;
        r->clu = clu;
        r->len = len;
    }
    n->run_clus += len;
    return EX_OK;
}

/* Learn the chain until file cluster "upto" - 1 is known */
int node_load_runs(EXNODE *n, u32 upto)
{
    EXVOL *vol = n->vol;
    u32 clu;
    int err;

    if (upto > n->nclu) return EX_CORRUPT;
    if (n->run_clus >= upto) return EX_OK;
    if (n->nofat)
    {
        if (!clu_ok(vol, n->first) || n->first - EX_FIRST_CLU + (u64)n->nclu > vol->nclu) return EX_CORRUPT;
        n->nruns = n->run_clus = 0;
        return run_add(n, n->first, n->nclu);
    }
    if (!n->run_clus)
    {
        if (!clu_ok(vol, n->first)) return EX_CORRUPT;
        err = run_add(n, n->first, 1);
        if (err) return err;
    }
    while (n->run_clus < upto)
    {
        EXRUN *r = &n->runs[n->nruns - 1];
        err = fat_get(vol, r->clu + r->len - 1, &clu);
        if (err) return err;
        if (clu == EX_EOF_CLU)
        {
            os_log("exfat: chain of file at %x is shorter than the file\n", n->first);
            return EX_CORRUPT;
        }
        err = run_add(n, clu, 1);
        if (err) return err;
    }
    return EX_OK;
}

int exfat_map(EXNODE *n, u64 off, u64 *disk, u64 *len)
{
    EXVOL *vol = n->vol;
    u32 fclu = (u32)(off >> vol->csize_bits), lo, hi, want;
    EXRUN *r;
    int err;

    if ((off >> vol->csize_bits) >= n->nclu) return EX_END;
    /* a little further than asked, so that long transfers aren't cut up */
    want = n->nclu - fclu > 64 ? fclu + 64 : n->nclu;
    err = node_load_runs(n, want);
    if (err && want > fclu + 1) err = node_load_runs(n, fclu + 1);
    if (err) return err;
    lo = 0;
    hi = n->nruns;
    while (hi - lo > 1)
    {
        u32 mid = (lo + hi) / 2;
        if (n->runs[mid].fclu <= fclu) lo = mid; else hi = mid;
    }
    r = &n->runs[lo];
    *disk = clu_to_off(vol, r->clu + (fclu - r->fclu)) + (off & (vol->csize - 1));
    *len = ((u64)(r->fclu + r->len - fclu) << vol->csize_bits) - (off & (vol->csize - 1));
    return EX_OK;
}

static int shrink(EXNODE *n, u32 clusters)
{
    EXVOL *vol = n->vol;
    int err = node_load_runs(n, n->nclu);
    if (err) return err;

    if (clusters && !n->nofat)
    {
        u32 i = n->nruns - 1;
        while (n->runs[i].fclu >= clusters) i--;
        err = cut_later(vol, n->runs[i].clu + (clusters - 1 - n->runs[i].fclu));
        if (err) return err;
    }
    while (n->nruns && n->run_clus > clusters)
    {
        EXRUN *r = &n->runs[n->nruns - 1];
        u32 keep = r->fclu < clusters ? clusters - r->fclu : 0;
        free_later(vol, r->clu + keep, r->len - keep);
        if (n->attr & EXATTR_DIR)
            blk_drop(vol, clu_to_off(vol, r->clu + keep), (u64)(r->len - keep) << vol->csize_bits);
        n->run_clus -= r->len - keep;
        r->len = keep;
        if (!keep) n->nruns--;
    }
    n->nclu = clusters;
    if (!clusters)
    {
        n->first = 0;
        n->nofat = 0;
    }
    exfat_touch(n);
    return EX_OK;
}

static int grow(EXNODE *n, u32 clusters)
{
    EXVOL *vol = n->vol;
    u32 had = n->nclu, had_first = n->first, need = clusters - had, clu, len, last, i;
    u8 had_nofat = n->nofat;
    int err;

    /* If the file was just shortened, its old length on the disk still needs the old link */
    for (i = 0, last = 0; !n->nofat && had && i < vol->ncuts && !last; i++)
    {
        err = node_load_runs(n, had);
        if (err) return err;
        last = vol->cuts[i] == n->runs[n->nruns - 1].clu + n->runs[n->nruns - 1].len - 1;
    }
    if (last || (need > vol->nclu - vol->used && vol->pending))
    {
        err = exfat_commit(vol);
        if (!err) err = exfat_begin(vol);
        if (err) return err;
    }
    if (need > vol->nclu - vol->used) return EX_NOSPACE;
    err = node_load_runs(n, had);
    if (err) return err;
    if (!had) n->nofat = 1;

    while (need)
    {
        last = n->nruns ? n->runs[n->nruns - 1].clu + n->runs[n->nruns - 1].len - 1 : 0;
        err = find_free(vol, last ? last + 1 : 0, need, &clu, &len);
        if (err) break;
        if (last && clu != last + 1 && n->nofat)
        {
            /* no longer in one piece: from now on the FAT tells where it goes on */
            err = fat_chain(vol, n->first, n->nclu, EX_EOF_CLU);
            if (err) break;
            n->nofat = 0;
        }
        err = run_add(n, clu, len);
        if (err) break;
        bits_set(vol, clu, len, 1);
        vol->used += len;
        if (!last) n->first = clu;
        n->nclu += len;
        need -= len;
        if (!n->nofat)
        {
            err = fat_chain(vol, clu, len, EX_EOF_CLU);
            if (!err && n->is_root)
            {
                /* No entry with a length protects the root directory: its new cluster
                 * has to be complete before the link to it can reach the disk */
                if (vol->need_flush) err = os_flush(vol);
                if (!err) err = alloc_write(vol);
                if (!err) err = blk_write(vol, 1);
                if (!err) err = os_flush(vol);
            }
            if (!err) err = fat_set(vol, last, clu);
            if (err) break;
        }
        vol->alloc_hint = clu - EX_FIRST_CLU + len;
    }
    if (!err)
    {
        exfat_touch(n);
        return EX_OK;
    }

    /* Nothing on the disk points to the new clusters yet, give them back right away */
    while (n->run_clus > had)
    {
        EXRUN *r = &n->runs[n->nruns - 1];
        u32 keep = r->fclu < had ? had - r->fclu : 0;
        i = r->len - keep;
        bits_set(vol, r->clu + keep, i, 0);
        vol->used -= i;
        n->run_clus -= i;
        r->len = keep;
        if (!keep) n->nruns--;
    }
    n->nclu = had;
    n->first = had_first;
    if (!had) n->nofat = had_nofat;
    else if (!n->nofat) cut_later(vol, n->runs[n->nruns - 1].clu + n->runs[n->nruns - 1].len - 1);
    exfat_touch(n);
    return err;
}

int exfat_resize_alloc(EXNODE *n, u32 clusters)
{
    int err;
    if (clusters == n->nclu) return EX_OK;
    err = exfat_begin(n->vol);
    if (err) return err;
    return clusters < n->nclu ? shrink(n, clusters) : grow(n, clusters);
}
