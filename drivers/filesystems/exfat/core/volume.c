/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Opening a volume, and getting changes onto it in a safe order
 * COPYRIGHT:   Based on fs/exfat/super.c and nls.c of the Linux kernel,
 *              Copyright (C) 2012-2013 Samsung Electronics Co., Ltd.
 */

#include "exfat_core.h"

u32 exfat_boot_sum(u32 sum, const u8 *data, u32 len, int first)
{
    u32 i;
    for (i = 0; i < len; i++)
    {
        /* the flags and the fill level may change without a new checksum */
        if (first && (i == 106 || i == 107 || i == 112)) continue;
        sum = ((sum << 31) | (sum >> 1)) + data[i];
    }
    return sum;
}

int exfat_check_boot(const u8 *sect0, u64 dev_bytes)
{
    const EXBOOT *b = (const EXBOOT *)sect0;
    u64 heap, sectors;
    u32 i;

    if (b->signature != 0xAA55 || memcmp(b->name, "EXFAT   ", 8)) return EX_NOTEXFAT;
    for (i = 0; i < sizeof(b->zero); i++) if (b->zero[i]) return EX_NOTEXFAT;
    if (b->sect_bits < 9 || b->sect_bits > 12 || b->spc_bits > 25 - b->sect_bits) return EX_CORRUPT;
    if ((b->revision >> 8) != 1) return EX_CORRUPT;
    if (b->num_fats != 1 && b->num_fats != 2) return EX_CORRUPT;
    if (!b->clu_count || b->clu_count > 0xFFFFFFF5u) return EX_CORRUPT;
    sectors = b->vol_length;
    if (sectors > (~(u64)0 >> b->sect_bits)) return EX_CORRUPT;
    if (dev_bytes && (sectors << b->sect_bits) > dev_bytes) return EX_CORRUPT;
    if (b->fat_offset < 24 || b->fat_length < ((((u64)b->clu_count + 2) * 4 - 1) >> b->sect_bits) + 1) return EX_CORRUPT;
    if (b->fat_length > (0xFFFFFFFFu >> b->sect_bits)) return EX_CORRUPT;
    heap = (u64)b->fat_offset + (u64)b->fat_length * b->num_fats;
    if (b->heap_offset < heap) return EX_CORRUPT;
    if (b->heap_offset + ((u64)b->clu_count << b->spc_bits) > sectors) return EX_CORRUPT;
    if (b->root_clu < 2 || b->root_clu - 2 >= b->clu_count) return EX_CORRUPT;
    return EX_OK;
}

static int read_boot(EXVOL *vol, u8 *buf, u32 sect, u32 base, u64 dev_bytes)
{
    u32 sum = 0, i, *p;
    int err = os_read(vol, (u64)base * sect, buf, sect * 12);
    if (err) return err;
    err = exfat_check_boot(buf, dev_bytes);
    if (err) return err;
    if ((1u << ((EXBOOT *)buf)->sect_bits) != sect) return EX_CORRUPT;
    for (i = 0; i < 11; i++) sum = exfat_boot_sum(sum, buf + i * sect, sect, !i);
    p = (u32 *)(buf + 11 * sect);
    for (i = 0; i < sect / 4; i++) if (p[i] != sum) return EX_CORRUPT;
    return EX_OK;
}

static int load_upcase(EXVOL *vol, const EXENT *e)
{
    EXNODE n;
    EXINFO info;
    u8 *buf;
    u32 bytes, done, sum = 0, i, c;
    int err = EX_OK;

    if (!e->upcase.size || e->upcase.size > 131072 || (e->upcase.size & 1)) return EX_CORRUPT;
    bytes = (u32)e->upcase.size;
    vol->upcase = os_alloc(65536 * 2);
    buf = os_alloc((bytes + vol->sect - 1) & ~(vol->sect - 1));
    if (!buf || !vol->upcase)
    {
        if (buf) os_free(buf);
        return EX_NOMEM;
    }
    memset(&info, 0, sizeof(info));
    memset(&n, 0, sizeof(n));
    info.first = e->upcase.clu;
    info.size = bytes;
    exfat_node_init(&n, &vol->root, &info);
    for (done = 0; done < bytes && !err; )
    {
        u64 disk, len;
        err = exfat_map(&n, done, &disk, &len);
        if (err) break;
        if (len > ((bytes - done + vol->sect - 1) & ~(vol->sect - 1))) len = (bytes - done + vol->sect - 1) & ~(vol->sect - 1);
        err = os_read(vol, disk, buf + done, (u32)len);
        done += (u32)len;
    }
    exfat_node_free(&n);
    if (!err)
    {
        for (i = 0; i < bytes; i++) sum = ((sum << 31) | (sum >> 1)) + buf[i];
        if (sum != e->upcase.checksum) err = EX_CORRUPT;
    }
    if (!err)
    {
        const u16 *t = (const u16 *)buf;
        for (i = 0; i < 65536; i++) vol->upcase[i] = (u16)i;
        for (i = 0, c = 0; i < bytes / 2 && c < 65536; i++)
        {
            if (t[i] == 0xFFFF && i + 1 < bytes / 2) c += t[++i];   /* that many stay as they are */
            else vol->upcase[c++] = t[i];
        }
    }
    os_free(buf);
    return err;
}

static int load_root(EXVOL *vol, u32 clu)
{
    EXNODE *r = &vol->root;
    EXENT e;
    u32 i, have = 0;
    int err;

    memset(r, 0, sizeof(*r));
    r->vol = vol;
    r->attr = EXATTR_DIR;
    r->is_root = 1;
    r->first = clu;
    while (clu != EX_EOF_CLU)
    {
        r->nclu++;
        if ((u64)(r->nclu - 1) << vol->csize_bits > (u64)EX_MAX_DIRENTS * EX_ENT_SIZE) return EX_CORRUPT;
        err = fat_get(vol, clu, &clu);
        if (err) return err;
    }
    r->size = r->valid = (u64)r->nclu << vol->csize_bits;

    for (i = 0; have != 3; i++)
    {
        err = dir_rw(r, i, 1, &e, 0);
        if (err == EX_END || (!err && e.type == ENT_UNUSED)) return EX_CORRUPT;
        if (!err && e.type == ENT_BITMAP && !(e.alloc.flags & 1) && !(have & 1))
        {
            err = alloc_load(vol, e.alloc.clu, e.alloc.size);
            have |= 1;
        }
        else if (!err && e.type == ENT_UPCASE && !(have & 2))
        {
            err = load_upcase(vol, &e);
            have |= 2;
        }
        if (err) return err;
    }
    return EX_OK;
}

int exfat_mount(EXVOL *vol, void *dev, u64 dev_bytes, int readonly)
{
    u8 *buf;
    EXBOOT *b;
    u32 sect;
    int err;

    memset(vol, 0, sizeof(*vol));
    vol->dev = dev;
    vol->readonly = (u8)readonly;
    vol->top = &vol->root;
    buf = os_alloc(4096 * 12);
    if (!buf) return EX_NOMEM;
    b = (EXBOOT *)buf;
    err = os_read(vol, 0, buf, 4096);
    if (err) goto out;
    err = exfat_check_boot(buf, dev_bytes);
    if (err == EX_NOTEXFAT) goto out;
    sect = b->sect_bits >= 9 && b->sect_bits <= 12 ? 1u << b->sect_bits : 512;
    err = read_boot(vol, buf, sect, 0, dev_bytes);
    if (err == EX_CORRUPT)
    {
        /* There is a second copy. Good enough to get the files off. */
        err = read_boot(vol, buf, sect, 12, dev_bytes);
        vol->readonly = 1;
        if (err == EX_NOTEXFAT) err = EX_CORRUPT;
        if (!err) os_log("exfat: first boot region is damaged, reading only\n");
    }
    if (err) goto out;
    if (b->num_fats != 1) vol->readonly = 1;    /* TexFAT, made by some Windows CE devices */

    vol->sect_bits = b->sect_bits;
    vol->sect = 1u << b->sect_bits;
    vol->csize_bits = b->sect_bits + b->spc_bits;
    vol->csize = 1u << vol->csize_bits;
    vol->vol_bytes = b->vol_length << b->sect_bits;
    vol->fat_bytes = b->fat_length << b->sect_bits;
    vol->fat_off = (u64)b->fat_offset << b->sect_bits;
    if (b->num_fats == 2 && (b->flags & VOLFLAG_ACTIVEFAT)) vol->fat_off += vol->fat_bytes;
    vol->heap_off = (u64)b->heap_offset << b->sect_bits;
    vol->nclu = b->clu_count;
    vol->serial = b->serial;
    vol->disk_flags = b->flags;
    vol->percent = b->percent;
    vol->was_dirty = !!(b->flags & VOLFLAG_DIRTY);
    vol->bs = vol->csize < 4096 ? vol->csize : 4096;
    /* the FAT has to consist of whole blocks */
    if (vol->fat_bytes % vol->bs) vol->bs = vol->sect;

    err = load_root(vol, b->root_clu);
out:
    os_free(buf);
    if (err) exfat_unmount(vol);
    return err;
}

void exfat_unmount(EXVOL *vol)
{
    blk_free_all(vol);
    exfat_node_free(&vol->root);
    if (vol->bitmap) os_free(vol->bitmap);
    if (vol->bmdirty) os_free(vol->bmdirty);
    if (vol->upcase) os_free(vol->upcase);
    if (vol->frees) os_free(vol->frees);
    if (vol->cuts) os_free(vol->cuts);
    vol->bitmap = vol->bmdirty = NULL;
    vol->upcase = NULL;
    vol->frees = NULL;
    vol->cuts = NULL;
}

u32 exfat_free_clusters(EXVOL *vol)
{
    return vol->nclu - vol->used + vol->pending;
}

static int write_flags(EXVOL *vol, u16 flags)
{
    u8 *buf = os_alloc(vol->sect);
    EXBOOT *b = (EXBOOT *)buf;
    int err;

    if (!buf) return EX_NOMEM;
    err = os_read(vol, 0, buf, vol->sect);
    if (!err && memcmp(b->name, "EXFAT   ", 8)) err = EX_CORRUPT;
    if (!err)
    {
        b->flags = flags;
        b->percent = (u8)((u64)(vol->used - vol->pending) * 100 / vol->nclu);
        err = os_write(vol, 0, buf, vol->sect);
    }
    os_free(buf);
    if (!err) vol->disk_flags = flags;
    return err;
}

int exfat_begin(EXVOL *vol)
{
    int err;
    if (vol->readonly) return EX_READONLY;
    if (vol->disk_flags & VOLFLAG_DIRTY) return EX_OK;
    err = write_flags(vol, vol->disk_flags | VOLFLAG_DIRTY);
    vol->need_flush = 1;
    return err;
}

/*
 * exFAT has no journal, so the order of the writes has to keep the volume sane. The device
 * may be pulled out at any point in here:
 *  1. Bitmap and FAT of new clusters. Until 2 nothing points to them: at worst lost space.
 *  2. The directory entries, new, changed and deleted.
 *  3. Only now, that no entry on the disk knows them any more, clusters become free.
 */
int exfat_commit(EXVOL *vol)
{
    int err;

    if (!vol->changed && !vol->need_flush) return EX_OK;
    if (vol->readonly) return EX_READONLY;

    while (vol->dirty_nodes)
    {
        err = node_write_entry(vol->dirty_nodes);
        if (err) return err;
    }

    if (vol->need_flush && (err = os_flush(vol))) return err;
    vol->need_flush = 0;
    if ((err = alloc_write(vol))) return err;
    if ((err = blk_write(vol, 1))) return err;
    if ((err = os_flush(vol))) return err;

    if ((err = blk_write(vol, 0))) return err;
    if ((err = os_flush(vol))) return err;

    if (vol->nfrees || vol->ncuts)
    {
        if ((err = alloc_finish_frees(vol))) return err;
        if ((err = blk_write(vol, 1))) return err;
        if ((err = alloc_write(vol))) return err;
        if ((err = os_flush(vol))) return err;
    }
    vol->changed = 0;
    return EX_OK;
}

int exfat_mark_clean(EXVOL *vol)
{
    int err = exfat_commit(vol);
    if (err) return err;
    /* A volume that already had the mark when it came needs a check first */
    if (!(vol->disk_flags & VOLFLAG_DIRTY) || vol->was_dirty || vol->readonly) return EX_OK;
    err = write_flags(vol, vol->disk_flags & ~VOLFLAG_DIRTY);
    if (!err) err = os_flush(vol);
    return err;
}

int exfat_get_label(EXVOL *vol, u16 *name, u8 *len)
{
    EXENT e;
    u32 i;
    int err;

    *len = 0;
    for (i = 0; ; i++)
    {
        err = dir_rw(vol->top, i, 1, &e, 0);
        if (err == EX_END || (!err && e.type == ENT_UNUSED)) return EX_OK;
        if (err) return err;
        if (e.type != ENT_LABEL) continue;
        *len = e.label.len > 11 ? 11 : e.label.len;
        memcpy(name, e.label.ch, *len * 2);
        return EX_OK;
    }
}

int exfat_set_label(EXVOL *vol, const u16 *name, u8 len)
{
    EXENT e;
    u32 i;
    int err;

    if (len > 11 || (len && !exfat_name_ok(name, len))) return EX_NAME;
    err = exfat_begin(vol);
    if (err) return err;
    for (i = 0; ; i++)
    {
        err = dir_rw(vol->top, i, 1, &e, 0);
        if (err == EX_END || (!err && e.type == ENT_UNUSED))
        {
            err = dir_add_slot(vol->top, 1, &i);
            break;
        }
        if (err || (e.type & 0x7F) == (ENT_LABEL & 0x7F)) break;
    }
    if (err) return err;
    memset(&e, 0, sizeof(e));
    e.label.type = ENT_LABEL;
    e.label.len = len;
    memcpy(e.label.ch, name, len * 2);
    return dir_rw(vol->top, i, 1, &e, 1);
}
