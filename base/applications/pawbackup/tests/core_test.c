/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests of the backup itself, on any Linux computer: sh tests/run.sh
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../core/pb.h"

extern long test_plug, test_changes;
extern PB_STATUS test_plug_status;
static int checks;
#define CHECK(x) do { checks++; if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
static const char *Dir;
static char Cmd[2000];
static void sh(const char *format, const char *a) { snprintf(Cmd, sizeof(Cmd), format, a, a, a); if (system(Cmd)) {} }
static uint32_t Seed = 1;
static int Small;
static uint32_t rnd(void) { Seed ^= Seed << 13; Seed ^= Seed >> 17; Seed ^= Seed << 5; return Seed; }

/***** a pretend PC: files with content that can be made again from a number *****/
#define FILES 60
typedef struct { uint32_t Seed[FILES]; } PC;

static uint32_t size_of(uint32_t seed) { uint32_t s = Seed, n; Seed = seed * 2654435761u | 1; rnd(); n = rnd() % 10; n = n < 6 ? rnd() % 5000 : Small ? rnd() % 60000 : n < 9 ? rnd() % 400000 : 1000000 + rnd() % 3000000; Seed = s; return n; }
static void content(uint32_t seed, uint8_t *data, uint32_t size)
{
    uint32_t s = Seed, i; int soft = seed & 1;
    Seed = seed * 7919u | 1;
    for (i = 0; i < size; i++) { if (!(i & 3)) rnd(); data[i] = soft ? "paw os"[(Seed >> (i & 3)) % 6] : (uint8_t)(Seed >> (8 * (i & 3))); }
    Seed = s;
}
static void name16(int file, uint8_t *path, uint32_t *chars)
{
    char text[40]; int i;
    *chars = snprintf(text, sizeof(text), "folder%d\\file%03d.dat", file / 10, file);
    for (i = 0; text[i]; i++) { path[i * 2] = text[i]; path[i * 2 + 1] = 0; }
}

static PB_STATUS save(PB_REPO *repo, const PC *pc, const char *name)
{
    PB_WRITER *writer = pb_writer_new(repo);
    PB_DAY day; PB_ENTRY entry; PB_STATUS status = PB_OK; int i;
    uint8_t *data = malloc(4100000), path[100]; PB_ID ids[64];
    memset(&day, 0, sizeof(day)); strcpy(day.Name, name); strcpy(day.Title, "Test"); day.Time = 5;
    for (i = 0; i < FILES && !status; i++)
    {
        uint32_t size = size_of(pc->Seed[i]), at = 0, n = 0;
        content(pc->Seed[i], data, size);
        while (at < size && !status) { uint32_t cut = pb_cut(data + at, size - at); status = pb_put(repo, data + at, cut, &ids[n++]); at += cut; }
        memset(&entry, 0, sizeof(entry));
        name16(i, path, &entry.PathChars);
        entry.Type = PB_FILE; entry.Path = path; entry.Size = size; entry.Written = pc->Seed[i]; entry.IdCount = n; entry.Ids = (uint8_t *)ids;
        entry.Security = (const uint8_t *)"descriptor"; entry.SecuritySize = 10;
        entry.StreamCount = i % 7 == 0; entry.Streams[0].Name = (const uint8_t *)":\0n\0"; entry.Streams[0].NameChars = 2;
        if (!status) status = pb_writer_add(writer, &entry);
        day.Files++; day.Bytes += size;
    }
    if (!status) status = pb_writer_end(writer, &day); else pb_writer_free(writer);
    if (!status) status = pb_day_write(repo, &day);
    pb_day_free(&day); free(data);
    return status;
}

/* PB_OK only if every byte is right */
static PB_STATUS compare(PB_REPO *repo, const PC *pc, const char *name)
{
    PB_DAY day; PB_ENTRY entry; PB_READER *reader; int i = 0;
    uint8_t *got = malloc(PB_MAX_CHUNK), *want = malloc(4100000), path[100];
    PB_STATUS status = pb_day_read(repo, name, &day);
    if (status) { free(got); free(want); return status; }
    reader = pb_reader_new(repo, &day);
    while (!(status = pb_reader_next(reader, &entry)))
    {
        uint32_t size = size_of(pc->Seed[i]), at = 0, n, chars, k;
        name16(i, path, &chars);
        CHECK(chars == entry.PathChars && !memcmp(path, entry.Path, chars * 2) && entry.Size == size && entry.Written == pc->Seed[i]);
        CHECK(entry.SecuritySize == 10 && !memcmp(entry.Security, "descriptor", 10) && entry.StreamCount == (i % 7 == 0));
        content(pc->Seed[i], want, size);
        for (k = 0; k < entry.IdCount && !status; k++)
        {
            PB_ID id; memcpy(id.b, entry.Ids + k * PB_ID_SIZE, PB_ID_SIZE);
            status = pb_get(repo, &id, got, PB_MAX_CHUNK, &n);
            if (!status) { CHECK(at + n <= size && !memcmp(got, want + at, n)); at += n; }
        }
        if (status) break;
        CHECK(at == size);
        i++;
    }
    if (status == PB_END && i == FILES) status = PB_OK;
    pb_reader_free(reader); pb_day_free(&day); free(got); free(want);
    return status;
}
static void change(PC *pc, int count) { while (count--) pc->Seed[rnd() % FILES] = rnd() | 1; }

static PB_KEY *fresh_key(void) { static PB_KEY key; CHECK(os_random(key.b, sizeof(key.b))); return &key; }

int main(int argc, char **argv)
{
    char code[PB_CODE_TEXT], again[PB_CODE_TEXT], messy[80], path[600], names3[40][40];
    PB_REPO *repo; PC pc[40]; int i, locked; uint32_t bad; PB_STATUS status;
    uint8_t mac[32], text[64]; PB_KEY key;

    setvbuf(stdout, NULL, _IOLBF, 0); Dir = argc > 1 ? argv[1] : "/tmp/pbtest"; Seed = argc > 2 ? atoi(argv[2]) : 1; if (!Seed) Seed = 1;
    snprintf(path, sizeof(path), "%s/disk", Dir);
    sh("rm -rf %s; mkdir -p %s", Dir);

    for (i = 0; i < FILES; i++) pc[0].Seed[i] = rnd() | 1;
    if (argc > 3 && *argv[3] != 'b') { CHECK(pb_code_make(code)); goto plug; }

    /* RFC 4231 test 2; and the GCM test vector for a 256 bit key of zeros, one block of zeros */
    pb_hmac((const uint8_t *)"Jefe", 4, "what do ya want ", 16, "for nothing?", 12, mac);
    CHECK(!memcmp(mac, "\x5b\xdc\xc1\x46\xbf\x60\x75\x4e\x6a\x04\x24\x26\x08\x95\x75\xc7\x5a\x00\x3f\x08\x9d\x27\x39\x83\x9d\xec\x58\xb9\x64\xec\x38\x43", 32));
    memset(&key, 0, sizeof(key)); memset(text, 0, sizeof(text));
    CHECK(pb_seal(&key, 0, NULL, 0, text, 16, text + 16));
    CHECK(!memcmp(text + 16, "\xce\xa7\x40\x3d\x4d\x60\x6b\x6e\x07\x4e\xc5\xd3\xba\xf3\x9d\x18\xd0\xd1\xc8\xa7\x99\x99\x6b\xf0\x26\x5b\x98\xb5\xd4\x8a\xb9\x19", 32));

    /* codes */
    CHECK(pb_code_make(code) && strlen(code) == 29);
    snprintf(messy, sizeof(messy), " %s ", code); for (i = 0; messy[i]; i++) if (messy[i] >= 'A' && messy[i] <= 'Z') messy[i] += 32;
    CHECK(pb_code_read(messy, again) && !strcmp(code, again));
    messy[3] = messy[3] == 'x' ? 'y' : 'x'; status = 0; for (i = 0; i < 1; i++) status += pb_code_read(messy, again);
    CHECK(!pb_code_read("ABCDE", again));

    /* cuts: something put into the middle only changes the pieces around it */
    {
        uint32_t size = 20 << 20, at, a[200], na = 0, b[200], nb = 0, same = 0, j; uint8_t *data = malloc(size + 100);
        content(2, data, size);
        for (at = 0; at < size; ) { uint32_t c = pb_cut(data + at, size - at); CHECK(c && c <= PB_MAX_CHUNK); at += c; a[na++] = size - at; }
        memmove(data + 5000100, data + 5000000, size - 5000000);
        for (at = 0; at < size + 100; ) { at += pb_cut(data + at, size + 100 - at); b[nb++] = size + 100 - at; }
        for (i = 0; i < (int)na; i++) for (j = 0; j < nb; j++) same += a[i] == b[j] && a[i] < size - 5000000;
        CHECK(na >= 8 && na <= 60 && same >= na * 6 / 10); free(data);
    }

    /* a week of days, every one comes back */
    for (i = 0; i < FILES; i++) pc[0].Seed[i] = rnd() | 1;
    CHECK(pb_create(path, code, &repo) == PB_OK);
    for (i = 0; i < 7; i++) { uint64_t before = pb_written(repo); if (i) { pc[i] = pc[i - 1]; change(&pc[i], 3); } sprintf(names3[i], "day%02d", i); CHECK(save(repo, &pc[i], names3[i]) == PB_OK); if (i == 6) CHECK(pb_written(repo) - before < 14000000); }
    { PB_REPO *second; CHECK(pb_open(path, code, NULL, &second) == PB_BUSY); }
    key = *pb_key(repo); pb_close(repo);
    CHECK(pb_exists(path) && pb_is_locked(path, &locked) == PB_OK && locked);
    CHECK(pb_open(path, NULL, NULL, &repo) == PB_WRONG_KEY);
    { char other[PB_CODE_TEXT]; pb_code_make(other); CHECK(pb_open(path, other, NULL, &repo) == PB_WRONG_KEY); }
    CHECK(pb_open(path, NULL, &key, &repo) == PB_OK); pb_close(repo);
    CHECK(pb_open(path, code, NULL, &repo) == PB_OK && !pb_damaged_packs(repo));
    for (i = 0; i < 7; i++) CHECK(compare(repo, &pc[i], names3[i]) == PB_OK);

    /* old days go, the others stay, and room comes back */
    for (i = 0; i < 5; i++) CHECK(pb_day_delete(repo, names3[i]) == PB_OK);
    CHECK(pb_clean(repo, NULL, NULL) == PB_OK);
    for (i = 5; i < 7; i++) CHECK(compare(repo, &pc[i], names3[i]) == PB_OK);
    pb_close(repo);
    sh("rm -f %s/disk/index.paw", Dir);
    CHECK(pb_open(path, code, NULL, &repo) == PB_OK && !pb_damaged_packs(repo));
    for (i = 5; i < 7; i++) CHECK(compare(repo, &pc[i], names3[i]) == PB_OK);
    CHECK(pb_check(repo, 0, 1, &bad, NULL, NULL) == PB_OK && !bad);

    /* a pack goes bad: it is noticed, nothing wrong ever comes out, and the next backup heals it */
    sh("f=$(ls -S %s/disk/data/*/*.paw | head -1); printf 'oops' | dd of=$f bs=1 seek=5000 conv=notrunc 2>/dev/null", Dir);
    status = compare(repo, &pc[6], names3[6]);
    CHECK(status == PB_DAMAGED || status == PB_OK);   /* wrong bytes would have stopped the test in compare */
    CHECK(pb_check(repo, 0, 1, &bad, NULL, NULL) == PB_OK && bad == 1);
    CHECK(save(repo, &pc[6], "healed") == PB_OK && compare(repo, &pc[6], "healed") == PB_OK && compare(repo, &pc[6], names3[6]) == PB_OK);
    pb_close(repo);
    /* a pack that is cut short, and a keys file that is lost */
    sh("f=$(ls -S %s/disk/data/*/*.paw | head -1); truncate -s 9999 $f; rm %s/disk/keys-1.paw", Dir);
    CHECK(pb_open(path, code, NULL, &repo) == PB_OK && pb_damaged_packs(repo) == 1);
    CHECK(access(strcat(strcpy(Cmd, path), "/keys-1.paw"), F_OK) == 0);
    CHECK(save(repo, &pc[6], "healed2") == PB_OK && compare(repo, &pc[6], "healed2") == PB_OK);

    /* new keys: the old code and key are worth nothing, everything is still there */
    {
        char fresh[PB_CODE_TEXT]; CHECK(pb_code_make(fresh));
        CHECK(pb_rekey(repo, fresh, fresh_key(), NULL, NULL) == PB_OK && !pb_rekey_pending(repo));
        CHECK(compare(repo, &pc[6], "healed2") == PB_OK); pb_close(repo);
        CHECK(pb_open(path, code, NULL, &repo) == PB_WRONG_KEY && pb_open(path, NULL, &key, &repo) == PB_WRONG_KEY);
        CHECK(pb_open(path, fresh, NULL, &repo) == PB_OK && compare(repo, &pc[6], "healed2") == PB_OK);
        CHECK(pb_rekey(repo, NULL, fresh_key(), NULL, NULL) == PB_OK); pb_close(repo);       /* and without a lock */
        CHECK(pb_is_locked(path, &locked) == PB_OK && !locked);
        CHECK(pb_open(path, NULL, NULL, &repo) == PB_OK && compare(repo, &pc[6], "healed2") == PB_OK); pb_close(repo);
    }
    printf("basics: %d checks passed\n", checks);
    if (argc > 3 && *argv[3] == 'b') return 0;

plug:
    /* The plug is pulled after every single change to the disk, during a save, a clean and new keys.
     * Afterwards the old day must be whole, and saving again must work. */
    {
        int job, cuts = 0; Small = 1; long at; char keep[700], fresh[PB_CODE_TEXT];
        snprintf(keep, sizeof(keep), "rm -rf %%s/try; cp -r %%s/base %%s/try");
        snprintf(path, sizeof(path), "%s/base", Dir);
        CHECK(pb_create(path, code, &repo) == PB_OK);
        pc[1] = pc[0]; change(&pc[1], 12); pc[2] = pc[1]; change(&pc[2], 12);
        CHECK(save(repo, &pc[0], "a") == PB_OK && save(repo, &pc[1], "b") == PB_OK && save(repo, &pc[1], "b2") == PB_OK); key = *pb_key(repo); pb_close(repo);
        snprintf(path, sizeof(path), "%s/try", Dir);
        for (job = 0; job < 4; job++)
        {
            if (argc > 3 && atoi(argv[3]) != job) continue;
            for (at = 0; ; at++)
            {
                int finished; PB_STATUS a, b;
                sh(keep, Dir); CHECK(pb_code_make(fresh));
                CHECK(pb_open(path, code, NULL, &repo) == PB_OK);
                if (job == 1) CHECK(pb_day_delete(repo, "a") == PB_OK);
                test_plug_status = job == 3 ? PB_FULL : PB_IO; test_changes = 0; test_plug = at;
                status = job == 1 ? pb_clean(repo, NULL, NULL) : job == 2 ? pb_rekey(repo, fresh, fresh_key(), NULL, NULL) : save(repo, &pc[2], "c");
                finished = test_changes < at; test_plug = -1; pb_close(repo); cuts++;
                a = pb_open(path, code, NULL, &repo);
                if (job == 2 && a == PB_WRONG_KEY) a = pb_open(path, fresh, NULL, &repo);
                CHECK(a == PB_OK && !pb_damaged_packs(repo));
                b = compare(repo, &pc[1], "b"); CHECK(b == PB_OK);
                if (job != 1) CHECK(compare(repo, &pc[0], "a") == PB_OK);
                if (job == 2) { CHECK(pb_rekey_continue(repo, NULL, NULL) == PB_OK && !pb_rekey_pending(repo)); CHECK(compare(repo, &pc[0], "a") == PB_OK && compare(repo, &pc[1], "b") == PB_OK); }
                CHECK(save(repo, &pc[2], "d") == PB_OK && compare(repo, &pc[2], "d") == PB_OK);
                CHECK(pb_clean(repo, NULL, NULL) == PB_OK && compare(repo, &pc[2], "d") == PB_OK && compare(repo, &pc[1], "b2") == PB_OK);
                pb_close(repo);
                if (finished) { CHECK(status == PB_OK); break; }
            }
        }
        printf("pulled the plug %d times, nothing lost\n", cuts);
    }
    sh("rm -rf %s", Dir);
    printf("all %d checks passed\n", checks);
    return 0;
}
