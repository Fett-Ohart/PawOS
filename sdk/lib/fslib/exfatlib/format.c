/*
 * PROJECT:     PawOS exFAT formatting and checking
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Making a new, empty exFAT volume
 */

#include "exdisk.h"

#define STEP 65536u

static void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }
static void p64(uint8_t *p, uint64_t v) { p32(p, (uint32_t)v); p32(p + 4, (uint32_t)(v >> 32)); }

static unsigned log2_of(uint32_t v)
{
    unsigned n = 0;
    while (v > 1) v >>= 1, n++;
    return n;
}

static uint32_t sum32(uint32_t sum, const uint8_t *p, uint32_t len, int boot)
{
    uint32_t i;
    for (i = 0; i < len; i++)
    {
        /* the flags and the "how full" number may change without a new sum */
        if (boot && (i == 106 || i == 107 || i == 112)) continue;
        sum = ((sum << 31) | (sum >> 1)) + p[i];
    }
    return sum;
}

static int zero_out(EXDISK *d, uint8_t *buf, uint64_t from, uint64_t to)
{
    memset(buf, 0, STEP);
    while (from < to)
    {
        uint32_t now = to - from < STEP ? (uint32_t)(to - from) : STEP;
        if (d->write(d->ctx, from, buf, now)) return EXD_IO;
        from += now;
    }
    return EXD_OK;
}

int exd_format(EXDISK *d, uint32_t cluster, uint64_t part_start, uint32_t serial,
               const uint16_t *label, unsigned label_len, int full)
{
    uint64_t fat, fat_len, heap, nclu = 0, align, bitmap_len, boot, pos;
    uint32_t bitmap_clu, upcase_clu, i, root, used, sum, copy, spc;
    uint8_t *buf;
    int err = EXD_OK;

    if (d->sect < 512 || d->sect > 4096 || (d->sect & (d->sect - 1))) return EXD_SIZE;
    if (d->size < 1024 * 1024 || label_len > 11) return EXD_SIZE;
    if (!cluster)
    {
        cluster = d->size <= 256ull << 20 ? 4096 : d->size <= 32ull << 30 ? 32768 : 131072;
        while (d->size / cluster > 0xFFFFFFF0u && cluster < 32u << 20) cluster *= 2;
    }
    if (cluster < d->sect || cluster > 32u << 20 || (cluster & (cluster - 1)) || d->size / cluster > 0xFFFFFFF0u) return EXD_CLUSTER;

    /* Sticks are fastest when things begin where their own blocks do */
    align = d->size >= 64ull << 20 ? 1u << 20 : 32768;
    if (align < d->sect) align = d->sect;
    boot = 24ull * d->sect;
    if (part_start % d->sect) part_start = 0;
    fat = (part_start + boot + align - 1) / align * align - part_start;
    fat_len = ((d->size - fat) / cluster + 2) * 4;
    fat_len = (fat_len + d->sect - 1) & ~(uint64_t)(d->sect - 1);
    heap = (part_start + fat + fat_len + align - 1) / align * align - part_start;
    if (heap + 8ull * cluster > d->size) return EXD_CLUSTER;
    nclu = (d->size - heap) / cluster;
    if (nclu > 0xFFFFFFF0u) return EXD_CLUSTER;
    if (heap / d->sect > 0xFFFFFFFFu) return EXD_CLUSTER;
    spc = cluster / d->sect;

    bitmap_len = (nclu + 7) / 8;
    bitmap_clu = (uint32_t)((bitmap_len + cluster - 1) / cluster);
    upcase_clu = (EXD_UPCASE_COUNT * 2 + cluster - 1) / cluster;
    root = 2 + bitmap_clu + upcase_clu;
    used = bitmap_clu + upcase_clu + 1;
    if (used >= nclu) return EXD_CLUSTER;

    buf = d->alloc(d->ctx, STEP);
    if (!buf) return EXD_NOMEM;

    if (full)
    {
        /* Can everything be read? A drive with bad spots is no place for photos. */
        uint64_t off = 0;
        unsigned last = 101;
        while (off < d->size)
        {
            uint32_t now = d->size - off < STEP ? (uint32_t)(d->size - off) & ~(d->sect - 1) : STEP;
            unsigned pc = (unsigned)(off * 95 / d->size);
            if (!now) break;
            if (d->read(d->ctx, off, buf, now)) { err = EXD_IO; goto out; }
            off += now;
            if (pc != last && d->progress(d->ctx, pc)) { err = EXD_STOPPED; goto out; }
            last = pc;
        }
    }

    /* The old file system goes first. If somebody pulls the stick now it's simply not formatted.
     * 128 KB: others keep their marks further in (Btrfs at 64 KB). */
    err = zero_out(d, buf, 0, fat < 128 * 1024 ? fat : 128 * 1024);
    if (!err && d->flush(d->ctx)) err = EXD_IO;
    if (err) goto out;

    /* FAT: bitmap, capital letters and root directory, each a chain */
    for (pos = 0; pos < fat_len && !err; pos += STEP)
    {
        uint32_t now = fat_len - pos < STEP ? (uint32_t)(fat_len - pos) : STEP;
        memset(buf, 0, STEP);
        for (i = 0; i < now / 4; i++)
        {
            uint64_t c = pos / 4 + i;
            if (c >= 2 + (uint64_t)used) break;
            p32(buf + i * 4, c == 0 ? 0xFFFFFFF8u : c == 1 || c == 1 + bitmap_clu || c == root - 1 || c == root ? 0xFFFFFFFFu : (uint32_t)c + 1);
        }
        if (d->write(d->ctx, fat + pos, buf, now)) err = EXD_IO;
        if (d->progress(d->ctx, 95 + (unsigned)(pos * 4 / fat_len))) err = EXD_STOPPED;
    }
    if (err) goto out;

    /* Bitmap */
    for (pos = 0; pos < (uint64_t)bitmap_clu * cluster; pos += STEP)
    {
        uint32_t now = (uint64_t)bitmap_clu * cluster - pos < STEP ? (uint32_t)(bitmap_clu * (uint64_t)cluster - pos) : STEP;
        memset(buf, 0, STEP);
        for (i = 0; i < now * 8 && pos * 8 + i < used; i++) buf[i / 8] |= (uint8_t)(1 << (i % 8));
        if (d->write(d->ctx, heap + pos, buf, now)) { err = EXD_IO; goto out; }
    }

    /* Capital letters */
    err = zero_out(d, buf, heap + (uint64_t)bitmap_clu * cluster, heap + (uint64_t)used * cluster);
    if (err) goto out;
    for (i = 0; i < EXD_UPCASE_COUNT; i++) p16(buf + i * 2, ExdUpcase[i]);
    if (d->write(d->ctx, heap + (uint64_t)bitmap_clu * cluster, buf, (EXD_UPCASE_COUNT * 2 + d->sect - 1) & ~(d->sect - 1))) { err = EXD_IO; goto out; }

    /* Root directory: name, bitmap, capital letters */
    memset(buf, 0, d->sect);
    buf[0] = label_len ? 0x83 : 0x03;
    buf[1] = (uint8_t)label_len;
    for (i = 0; i < label_len; i++) p16(buf + 2 + i * 2, label[i]);
    buf[32] = 0x81;
    p32(buf + 32 + 20, 2);
    p64(buf + 32 + 24, bitmap_len);
    buf[64] = 0x82;
    p32(buf + 64 + 4, EXD_UPCASE_SUM);
    p32(buf + 64 + 20, 2 + bitmap_clu);
    p64(buf + 64 + 24, EXD_UPCASE_COUNT * 2);
    if (d->write(d->ctx, heap + (uint64_t)(root - 2) * cluster, buf, d->sect) || d->flush(d->ctx)) { err = EXD_IO; goto out; }

    /* Start of the drive and its copy, the copy first */
    for (copy = 2; copy-- > 0 && !err; )
    {
        uint64_t base = copy ? 12ull * d->sect : 0;
        uint8_t first[512];

        sum = 0;
        for (i = 0; i < 12; i++)
        {
            memset(buf, 0, d->sect);
            if (i == 0)
            {
                /* no starting from here: two bytes jump, and code that just waits */
                buf[0] = 0xEB; buf[1] = 0x76; buf[2] = 0x90;
                memcpy(buf + 3, "EXFAT   ", 8);
                p64(buf + 64, part_start / d->sect);
                p64(buf + 72, d->size / d->sect);
                p32(buf + 80, (uint32_t)(fat / d->sect));
                p32(buf + 84, (uint32_t)(fat_len / d->sect));
                p32(buf + 88, (uint32_t)(heap / d->sect));
                p32(buf + 92, (uint32_t)nclu);
                p32(buf + 96, root);
                p32(buf + 100, serial);
                p16(buf + 104, 0x0100);
                buf[108] = (uint8_t)log2_of(d->sect);
                buf[109] = (uint8_t)log2_of(spc);
                buf[110] = 1;
                buf[111] = 0x80;
                buf[112] = (uint8_t)(used * 100ull / nclu);
                memset(buf + 120, 0xF4, 390);       /* hlt */
                buf[120] = 0xF4; buf[121] = 0xEB; buf[122] = 0xFD;
                p16(buf + 510, 0xAA55);
                memcpy(first, buf, 512);
            }
            else if (i < 9) p32(buf + d->sect - 4, 0xAA550000u);
            else if (i == 11)
            {
                uint32_t n;
                for (n = 0; n < d->sect / 4; n++) p32(buf + n * 4, sum);
            }
            if (i < 11) sum = sum32(sum, buf, d->sect, i == 0);
            /* The very first sector makes it a file system, so it comes last */
            if (i == 0 && !copy) continue;
            if (d->write(d->ctx, base + (uint64_t)i * d->sect, buf, d->sect)) { err = EXD_IO; break; }
        }
        if (!err && !copy)
        {
            if (d->flush(d->ctx)) err = EXD_IO;
            memset(buf, 0, d->sect);
            memcpy(buf, first, 512);
            if (!err && d->write(d->ctx, 0, buf, d->sect)) err = EXD_IO;
        }
        if (!err && d->flush(d->ctx)) err = EXD_IO;
    }
    if (!err) d->progress(d->ctx, 100);
out:
    d->free(d->ctx, buf);
    return err;
}
