/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test of the core on the build machine: random work, and pulling the stick
 *
 * exfat_test IMAGE SEED OPS CUTS [OUT]
 * Does random work on the image (made by mkfs.exfat) in memory and compares with a model.
 * All writes are recorded. Then the stick is "pulled" CUTS times: everything up to a random
 * flush is on it, of the writes after that a random part, cut at sector borders.
 * OUT gets the image at the end, for fsck.exfat; OUT.cutN some of the pulled ones.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include "../core/exfat_core.h"

#define NF 300
#define DIE(...) do { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } while (0)
#define T(x) do { int e_ = (x); if (e_) DIE("%s = %d", #x, e_); } while (0)

typedef struct { u64 off; u32 len; u8 *data; } W;
static u8 *img, *start_img;
static u64 isize, now = 134000000000000000ull;
static W *wlog;
static u32 nlog, maxlog;
static int logging, quiet;

void *os_alloc(size_t n) { return malloc(n); }
void os_free(void *p) { free(p); }

int os_read(EXVOL *v, u64 off, void *b, u32 len)
{
    if (off + len > isize) return EX_IO;
    if (v->sect && ((off | len) & (v->sect - 1))) DIE("unaligned read %llx %x", (unsigned long long)off, len);
    memcpy(b, (u8 *)v->dev + off, len);
    return 0;
}

static void rec(u64 off, u32 len, const void *d)
{
    if (!logging) return;
    if (nlog == maxlog) wlog = realloc(wlog, (maxlog = maxlog ? maxlog * 2 : 4096) * sizeof(W));
    wlog[nlog] = (W){ off, len, len ? malloc(len) : NULL };
    if (len) memcpy(wlog[nlog].data, d, len);
    nlog++;
}

int os_write(EXVOL *v, u64 off, const void *b, u32 len)
{
    if (off + len > isize) DIE("write outside");
    if ((off | len) & (v->sect - 1)) DIE("unaligned write");
    memcpy((u8 *)v->dev + off, b, len);
    rec(off, len, b);
    return 0;
}

int os_flush(EXVOL *v) { (void)v; rec(0, 0, NULL); return 0; }
void os_trim(EXVOL *v, u64 off, u64 len) { (void)v; (void)off; (void)len; }
u64 os_time(void) { return now += 20000000; }
void os_log(const char *f, ...)
{
    va_list a;
    if (quiet) return;
    va_start(a, f);
    vprintf(f, a);
    va_end(a);
}

/* The model. "touched" = changed since the last commit, so a cut may show it old or new */
typedef struct { int used, dir, parent, nlen, touched; u32 id; u16 name[256]; u64 size; EXNODE *n; } MF;
static MF f[NF];
typedef struct { u32 at; MF *s; } SNAP;     /* this is safe once the log got to "at" */
static SNAP *snaps;
static u32 nsnaps, nextid = 1;
static u8 tmp[1 << 22];

static u32 R(u32 n) { return (u32)(((u64)rand() << 16 ^ rand()) % n); }

static void pat(u8 *b, u32 id, u64 sec)
{
    u32 *p = (u32 *)b;
    for (int i = 0; i < 128; i++) p[i] = i & 1 ? (u32)sec * 2654435761u + i : id;
}

/* Every sector of a file tells whose it is */
static void check_file(EXVOL *v, EXNODE *n, u32 id, u64 want, int strict)
{
    u64 off, disk, len;
    u8 s[512], w[512];

    if (strict && n->size != want) DIE("file %u: size %llu, want %llu", id, (unsigned long long)n->size, (unsigned long long)want);
    if (strict && n->valid != n->size) DIE("file %u: only %llu valid", id, (unsigned long long)n->valid);
    for (off = 0; off < n->valid; )
    {
        T(exfat_map(n, off, &disk, &len));
        for (; len && off < n->valid; off += 512, disk += 512, len -= 512)
        {
            u32 k = n->valid - off < 512 ? (u32)(n->valid - off) : 512;
            memcpy(s, (u8 *)v->dev + disk, 512);
            pat(w, id, off / 512);
            if (memcmp(s, w, k)) DIE("file %u: foreign data at %llu (of %u)", id, (unsigned long long)off, *(u32 *)s);
        }
    }
}

static void write_data(EXVOL *v, MF *m, u64 from, u64 to)
{
    u64 off = from & ~511ull, disk, len, end = (to + 511) & ~511ull;
    while (off < end)
    {
        u64 d0, d1;
        u8 *t;
        T(exfat_map(m->n, off, &disk, &len));
        if (len > end - off) len = end - off;
        if (len > sizeof(tmp)) len = sizeof(tmp);
        for (u32 i = 0; i < len; i += 512) pat(tmp + i, m->id, (off + i) / 512);
        d0 = disk & ~(u64)(v->sect - 1);
        d1 = (disk + len + v->sect - 1) & ~(u64)(v->sect - 1);
        t = malloc(d1 - d0);
        memcpy(t, (u8 *)v->dev + d0, d1 - d0);
        memcpy(t + (disk - d0), tmp, len);
        T(os_write(v, d0, t, (u32)(d1 - d0)));
        free(t);
        off += len;
    }
}

static void take_snap(void)
{
    snaps = realloc(snaps, (nsnaps + 1) * sizeof(*snaps));
    snaps[nsnaps].at = nlog;
    snaps[nsnaps].s = malloc(sizeof(f));
    memcpy(snaps[nsnaps].s, f, sizeof(f));
    nsnaps++;
    for (int i = 0; i < NF; i++) f[i].touched = 0;
}

static int rnd_name(u16 *n)
{
    static const u16 set[] = { 'a','b','c','X','Y','Z','0','1','9',' ','_','.','-', 0xE4, 0xD6, 0x416, 0x3042, 0xD83D, 0xDE00 };
    int len = R(10) ? 1 + R(30) : 1 + R(255), i;
    for (i = 0; i < len; i++) n[i] = set[R(19)];
    if (n[len - 1] == '.' || n[len - 1] == ' ') n[len - 1] = 'q';
    return len;
}

static int below(int x, int d)
{
    for (; x > 0; x = f[x].parent) if (x == d) return 1;
    return 0;
}

static void walk(EXVOL *v, EXNODE *dir, MF *all, int parent, int strict, u8 *owner, u8 *seen, int depth)
{
    u32 idx = 0;
    int err;
    EXINFO in;

    if (depth > 200) DIE("directories in a circle");
    while (!(err = exfat_next(dir, &idx, &in)))
    {
        EXNODE n;
        int k, hit = -1, sure;
        memset(&n, 0, sizeof n);
        exfat_node_init(&n, dir, &in);
        for (u32 c = 0; c < n.nclu; c++)
        {
            u64 d, l;
            u32 i;
            if (exfat_map(&n, (u64)c << v->csize_bits, &d, &l)) DIE("clusters of an entry are not all there");
            i = (u32)((d - v->heap_off) >> v->csize_bits);
            if (!(v->bitmap[i >> 3] & (1 << (i & 7)))) DIE("used cluster %u is marked as free", i + 2);
            if (owner[i]++ && strict) DIE("cluster %u belongs to two files", i + 2);
        }
        for (k = 1; k < NF; k++)
            if (all[k].used && all[k].parent == parent && all[k].nlen == in.name_len && !memcmp(all[k].name, in.name, in.name_len * 2)) hit = k;
        if (strict && hit < 0) DIE("a file that should not be there");
        sure = hit >= 0 && (strict || !all[hit].touched);
        if (sure && seen[hit]++) DIE("found twice");
        if (sure && !!(in.attr & EXATTR_DIR) != all[hit].dir) DIE("kind");
        if (in.attr & EXATTR_DIR) walk(v, &n, all, hit >= 0 ? hit : -2, strict, owner, seen, depth + 1);
        else if (sure) check_file(v, &n, all[hit].id, all[hit].size, 1);
        else if (n.valid)
        {
            /* whose it is doesn't matter, but it must be one file's data all the way */
            u64 d, l;
            T(exfat_map(&n, 0, &d, &l));
            check_file(v, &n, *(u32 *)((u8 *)v->dev + d), 0, 0);
        }
        exfat_node_free(&n);
    }
    if (err != EX_END) DIE("listing: %d", err);
}

static void check_volume(u8 *m, MF *all, int strict)
{
    EXVOL *v = calloc(1, sizeof *v);
    u8 *owner, *seen = calloc(1, NF);
    u32 i, lost = 0;

    T(exfat_mount(v, m, isize, 0));
    owner = calloc(1, v->nclu);
    for (u32 c = v->root.first; c != EX_EOF_CLU; )
    {
        if (!(v->bitmap[(c - 2) >> 3] & (1 << ((c - 2) & 7)))) DIE("root directory marked as free");
        T(fat_get(v, c, &c));
    }
    walk(v, &v->root, all, 0, strict, owner, seen, 0);
    for (i = 1; i < NF; i++)
        if (all[i].used && !seen[i] && (strict || !all[i].touched)) DIE("file %u is gone", all[i].id);
    if (strict)
    {
        u32 c = v->root.first;
        while (c != EX_EOF_CLU)
        {
            owner[c - 2]++;
            T(fat_get(v, c, &c));
        }
        for (i = 0; i < size_to_clu(v, (v->nclu + 7) / 8); i++) owner[v->bitmap_clu - 2 + i]++;
        for (i = 0; i < v->nclu; i++) if ((v->bitmap[i >> 3] & (1 << (i & 7))) && !owner[i]) lost++;
        if (lost > size_to_clu(v, 5836)) DIE("%u clusters lost", lost);     /* the upcase table isn't counted */
        if (v->was_dirty) DIE("still marked as in use");
    }
    exfat_unmount(v);
    free(v);
    free(owner);
    free(seen);
}

static void save(const char *name, u8 *m)
{
    FILE *fp = fopen(name, "wb");
    fwrite(m, 1, isize, fp);
    fclose(fp);
}

static int commits, full, renames;

static void one_op(EXVOL *v)
{
    int x = 1 + R(NF - 1), r = R(100), d, i, k;
    MF *m = &f[x];
    EXINFO in;

    if (!m->used)
    {
        do d = R(NF); while (!f[d].used || !f[d].dir);
        m->nlen = rnd_name(m->name);
        k = exfat_find(f[d].n, m->name, m->nlen, &in);
        if (!k) return;
        if (k != EX_NOTFOUND) DIE("find %d", k);
        m->dir = !R(8);
        k = exfat_create(f[d].n, m->name, m->nlen, m->dir ? EXATTR_DIR : EXATTR_ARCHIVE, &in);
        if (k == EX_NOSPACE) { full++; return; }
        T(k);
        m->n = calloc(1, sizeof(EXNODE));
        exfat_node_init(m->n, f[d].n, &in);
        m->used = m->touched = 1;
        m->parent = d;
        m->id = nextid++;
        m->size = 0;
    }
    else if (r < 40 && !m->dir)
    {
        u64 old = m->size, want = old + 1 + (R(4) ? R(20000) : R(isize / 40));
        k = exfat_resize_alloc(m->n, size_to_clu(v, want) + (R(3) ? 0 : R(5)));
        if (k == EX_NOSPACE) { full++; return; }
        T(k);
        m->touched = 1;
        write_data(v, m, old, want);
        m->size = m->n->size = m->n->valid = want;
        exfat_touch(m->n);
        if (R(3)) T(exfat_resize_alloc(m->n, size_to_clu(v, want)));
    }
    else if (r < 52 && !m->dir)
    {
        m->size = R(3) ? R((u32)m->size + 1) : 0;
        m->n->size = m->n->valid = m->size;
        exfat_touch(m->n);
        m->touched = 1;
        T(exfat_resize_alloc(m->n, size_to_clu(v, m->size)));
    }
    else if (r < 62)
    {
        k = exfat_delete(m->n);
        if (m->dir)
        {
            int kids = 0;
            for (i = 1; i < NF; i++) kids |= f[i].used && f[i].parent == x;
            if (kids != (k == EX_NOTEMPTY)) DIE("delete dir %d %d", k, kids);
            if (k) return;
        }
        T(k);
        exfat_node_free(m->n);
        free(m->n);
        m->used = 0;
        m->touched = 1;
    }
    else if (r < 80)
    {
        u16 nn[256];
        int nl, o = -1;
        do d = R(NF); while (!f[d].used || !f[d].dir);
        if (m->dir && below(d, x)) return;
        nl = rnd_name(nn);
        if (!R(3) && !m->dir)
            for (i = 1; i < NF && o < 0; i++)
                if (f[i].used && i != x && !f[i].dir && f[i].parent == d) o = i;
        if (o >= 0)
        {
            nl = f[o].nlen;
            memcpy(nn, f[o].name, 512);
        }
        else if (!exfat_find(f[d].n, nn, nl, &in)) return;
        for (i = 1; i < NF; i++) if (f[i].used && below(i, x)) f[i].touched = 1;
        if (o >= 0) f[o].touched = 1;
        k = exfat_rename(m->n, f[d].n, nn, nl, o >= 0 ? f[o].n : NULL);
        if (k == EX_NOSPACE) { full++; return; }
        T(k);
        renames++;
        m->parent = d;
        m->nlen = nl;
        memcpy(m->name, nn, 512);
        if (o >= 0)
        {
            exfat_node_free(f[o].n);
            free(f[o].n);
            f[o].used = 0;
        }
    }
    else if (r < 84)
    {
        u16 l[11] = { 'S','t','i','c','k', '0' + R(10) }, g[11];
        u8 ll;
        k = exfat_set_label(v, l, 6);
        if (k == EX_NOSPACE) return;
        T(k);
        T(exfat_get_label(v, g, &ll));
        if (ll != 6 || memcmp(g, l, 12)) DIE("label");
    }
    else if (r < 95)
    {
        T(R(3) ? exfat_commit(v) : exfat_mark_clean(v));
        commits++;
        take_snap();
    }
    else if (!m->dir) check_file(v, m->n, m->id, m->size, 1);
}

static void cut_test(int cuts, const char *out)
{
    u8 *m = malloc(isize);
    u32 pos = 0, sect = 1u << start_img[108], s, j;
    char nm[300];

    quiet = 1;
    for (int q = 0; q < cuts; q++)
    {
        /* in rising order, so that the image can be carried forward */
        u32 pt = (u32)((u64)nlog * q / cuts) + R(nlog / cuts), fl = pt;
        MF *all = malloc(sizeof(f));
        while (fl > 0 && wlog[fl - 1].len) fl--;
        for (; pos < fl; pos++) if (wlog[pos].len) memcpy(start_img + wlog[pos].off, wlog[pos].data, wlog[pos].len);
        memcpy(m, start_img, isize);
        for (j = fl; j < pt; j++)
        {
            /* mode 0: in order, the last one half; 1: whole writes at random; 2: sectors at random */
            int mode = q % 3;
            if (mode == 1 && R(2)) continue;
            for (s = 0; wlog[j].data && s < wlog[j].len; s += sect)
            {
                if (mode == 0 && j == pt - 1 && s >= wlog[j].len / 2) break;
                if (mode == 2 && R(2)) continue;
                memcpy(m + wlog[j].off + s, wlog[j].data + s, sect);
            }
        }
        for (s = 0; s + 1 < nsnaps && snaps[s + 1].at <= fl; s++);
        memcpy(all, snaps[s].s, sizeof(f));
        for (j = 0; j < NF; j++) all[j].touched = s + 1 < nsnaps ? snaps[s + 1].s[j].touched : 0;
        if (out && q < 6)
        {
            snprintf(nm, sizeof nm, "%s.cut%d", out, q);
            save(nm, m);
        }
        check_volume(m, all, 0);
        free(all);
    }
    free(m);
}

int main(int c, char **a)
{
    FILE *fp;
    EXVOL *v = calloc(1, sizeof *v);
    int ops, cuts, i, k = 0;
    u32 used = 0;

    if (c < 5) return 2;
    fp = fopen(a[1], "rb");
    ops = atoi(a[3]);
    cuts = atoi(a[4]);
    fseek(fp, 0, SEEK_END);
    isize = ftell(fp);
    rewind(fp);
    img = malloc(isize);
    start_img = malloc(isize);
    if (fread(img, 1, isize, fp) != isize) return 1;
    fclose(fp);
    memcpy(start_img, img, isize);
    srand(atoi(a[2]));
    T(exfat_mount(v, img, isize, 0));
    v->tz = -24;
    f[0].used = f[0].dir = 1;
    f[0].n = &v->root;
    logging = 1;
    take_snap();
    for (i = 0; i < ops; i++) one_op(v);
    for (i = 1; i < NF; i++)
        if (f[i].used && !f[i].dir) T(exfat_resize_alloc(f[i].n, size_to_clu(v, f[i].n->size)));
    T(exfat_mark_clean(v));
    for (i = 0; i < (int)v->nclu; i++) used += (v->bitmap[i >> 3] >> (i & 7)) & 1;
    if (exfat_free_clusters(v) != v->nclu - used) DIE("free count");
    take_snap();
    logging = 0;
    check_volume(img, f, 1);
    if (c > 5) save(a[5], img);
    cut_test(cuts, c > 5 ? a[5] : NULL);
    for (i = 1; i < NF; i++) k += f[i].used;
    printf("ok seed %s: %d files, %d commits, %d renames, %d times full, %u writes, %d cuts\n", a[2], k, commits, renames, full, nlog, cuts);
    return 0;
}
