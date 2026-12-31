/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The folder on the backup disk: packs, days and keys. FORMAT.md has the picture.
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Two rules keep this safe when the power goes: a file is written under another name, flushed, and only then renamed;
 * and nothing is deleted before what replaces it is on the disk.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include "pb.h"

#define VERSION         1
#define PACK_ROOM       (32u << 20)     /* a pack is closed when it has this much */
#define PACK_HEADER     64
#define PACK_TRAILER    32
#define PACK_ENTRY      44
#define FOOTER_NUMBER   0xffffffffu
#define MAX_PATH_TEXT   1200
#define WINDOW          (1u << 20)      /* read ahead */
#define FLAG_ZSTD       1u
#define NO_PACK         0xffffffffu
#define MAX_OLD_KEYS    16

typedef struct
{
    PB_ID Id;
    uint32_t Pack;          /* NO_PACK: in the pack that is still in memory. */
    uint32_t Offset, Stored, Size, Flags;
    uint32_t Used;
} CHUNK;

typedef struct
{
    uint32_t Number;
    uint32_t Count;
    uint64_t Size;
    uint8_t KeyId[8];
    uint8_t Salt[32];
} PACK;

struct PB_REPO
{
    char Path[MAX_PATH_TEXT - 100];
    OS_FILE *Lock;
    PB_KEY Key;
    uint8_t KeyId[8];
    uint8_t RepoId[16];
    struct { uint8_t Id[8]; PB_KEY Key; } Old[MAX_OLD_KEYS];
    uint32_t OldCount;

    PACK *Packs;                    /* by number */
    uint32_t PackCount, PackRoom, NextPack, Damaged;

    CHUNK *Chunks;                  /* a hash table, empty where Size is 0 */
    uint32_t ChunkCount, ChunkRoom; /* a power of two */

    uint8_t *Open;                  /* the pack that is being filled */
    uint32_t OpenSize, OpenCount, OpenRoom;
    uint8_t OpenSalt[32];
    PB_KEY OpenKey;
    uint8_t *OpenList;              /* PACK_ENTRY each */
    uint32_t OpenListRoom;

    OS_FILE *Reading;               /* the pack that was read last */
    uint32_t ReadingPack;
    PB_KEY ReadingKey;
    uint8_t *Window;
    uint64_t WindowAt;
    uint32_t WindowSize;

    uint8_t *Scratch;
    size_t ScratchRoom;
    ZSTD_CCtx *Press;
    ZSTD_DCtx *Unpress;
    uint64_t Written;
    int IndexStale;
};

/***** little helpers *****/

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }
static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

static void pack_path(PB_REPO *repo, uint32_t number, const char *end, char *path)
{
    snprintf(path, MAX_PATH_TEXT, "%s/data/%02x/%08x.%s", repo->Path, (unsigned)(number & 0xff), (unsigned)number, end);
}

static void sub_key(const PB_KEY *master, const char *purpose, const uint8_t salt[32], PB_KEY *key)
{
    pb_hmac(master->b, sizeof(master->b), purpose, strlen(purpose), salt, 32, key->b);
}

static void key_id(const PB_KEY *master, uint8_t id[8])
{
    uint8_t hash[32];
    pb_hmac(master->b, sizeof(master->b), "key id", 6, NULL, 0, hash);
    memcpy(id, hash, 8);
}

static const PB_KEY *find_key(PB_REPO *repo, const uint8_t id[8])
{
    uint32_t i;
    if (!memcmp(id, repo->KeyId, 8))
        return &repo->Key;
    for (i = 0; i < repo->OldCount; i++)
        if (!memcmp(id, repo->Old[i].Id, 8))
            return &repo->Old[i].Key;
    return NULL;
}

static int need_scratch(PB_REPO *repo, size_t size)
{
    uint8_t *bigger;
    if (size <= repo->ScratchRoom)
        return 1;
    bigger = realloc(repo->Scratch, size);
    if (!bigger)
        return 0;
    repo->Scratch = bigger;
    repo->ScratchRoom = size;
    return 1;
}

static PB_STATUS read_file(const char *path, int fromdisk, uint8_t **data, size_t *size)
{
    OS_FILE *file;
    PB_STATUS status = os_open(path, fromdisk, &file);
    uint64_t length;

    *data = NULL;
    if (status)
        return status;
    length = os_size(file);
    if (length > (1u << 30))
        status = PB_DAMAGED;
    else if (!(*data = malloc((size_t)length + 1)))
        status = PB_NOMEM;
    else
        status = os_read(file, 0, *data, (size_t)length);
    os_close(file);
    if (status)
    {
        free(*data);
        *data = NULL;
        return status;
    }
    *size = (size_t)length;
    return PB_OK;
}

/* Written under another name, flushed, read back from the disk, compared, and only then given its name */
static PB_STATUS write_file(PB_REPO *repo, const char *path, const uint8_t *data, size_t size)
{
    char temporary[MAX_PATH_TEXT + 8];
    OS_FILE *file;
    uint8_t *back = NULL;
    size_t backsize = 0;
    PB_STATUS status;

    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    status = os_create(temporary, &file);
    if (status)
        return status;
    status = os_write(file, data, size);
    if (!status)
        status = os_flush(file);
    os_close(file);

    if (!status)
        status = read_file(temporary, 1, &back, &backsize);
    if (!status && (backsize != size || memcmp(back, data, size)))
        status = PB_IO;
    free(back);

    if (!status)
        status = os_rename(temporary, path);
    if (status)
        os_delete(temporary);
    else
        repo->Written += size;
    return status;
}

/* One sealed thing in a file of its own: kind, version, key, salt, content */
static PB_STATUS write_sealed(PB_REPO *repo, const char *path, const char kind[9], const uint8_t *data, size_t size)
{
    uint8_t *file = malloc(PACK_HEADER + size + PB_TAG_SIZE);
    PB_KEY key;
    PB_STATUS status = PB_IO;

    if (!file)
        return PB_NOMEM;
    memset(file, 0, PACK_HEADER);
    memcpy(file, kind, 8);
    put32(file + 8, VERSION);
    memcpy(file + 16, repo->KeyId, 8);
    if (os_random(file + 24, 32))
    {
        sub_key(&repo->Key, kind, file + 24, &key);
        if (pb_seal(&key, 0, file, PACK_HEADER, data, size, file + PACK_HEADER))
            status = write_file(repo, path, file, PACK_HEADER + size + PB_TAG_SIZE);
        pb_wipe(&key, sizeof(key));
    }
    free(file);
    return status;
}

/* *data has a zero behind it */
static PB_STATUS read_sealed(PB_REPO *repo, const char *path, const char kind[9], uint8_t **data, size_t *size, uint8_t keyid[8])
{
    uint8_t *file, *plain;
    size_t length;
    const PB_KEY *master;
    PB_KEY key;
    int good;
    PB_STATUS status = read_file(path, 0, &file, &length);

    *data = NULL;
    if (status)
        return status;
    if (length < PACK_HEADER + PB_TAG_SIZE || memcmp(file, kind, 8))
        status = PB_DAMAGED;
    else if (get32(file + 8) > VERSION)
        status = PB_NEWER;
    else if (!(master = find_key(repo, file + 16)))
        status = PB_DAMAGED;
    else
    {
        length -= PACK_HEADER + PB_TAG_SIZE;
        plain = malloc(length + 1);
        if (!plain)
            status = PB_NOMEM;
        else
        {
            sub_key(master, kind, file + 24, &key);
            good = pb_unseal(&key, 0, file, PACK_HEADER, file + PACK_HEADER, length, plain);
            pb_wipe(&key, sizeof(key));
            if (good)
            {
                plain[length] = 0;
                *data = plain;
                *size = length;
                if (keyid)
                    memcpy(keyid, file + 16, 8);
            }
            else
            {
                free(plain);
                status = PB_DAMAGED;
            }
        }
    }
    free(file);
    return status;
}

/***** the keys *****/

/*
 *   0 "PAWKEYS1"   8 version   12 locked   16 id of the backup   32 id of the key   40 count of old keys
 *  64 salt for the code   96 the key, sealed with the code (48), or plain if there is no lock
 * 144 salt for the old keys   176 old keys, each id (8) and sealed key (48)
 * end: HMAC of everything before it (32), SHA-256 of all of that (32)
 */
#define KEYS_FIXED 176
#define KEYS_OLD   56

static void code_key(const char *code, const uint8_t salt[32], PB_KEY *key)
{
    pb_hmac((const uint8_t *)code, strlen(code), "code", 4, salt, 32, key->b);
}

static PB_STATUS write_keys(PB_REPO *repo, const char *code, const uint8_t *keepslot)
{
    uint8_t file[KEYS_FIXED + MAX_OLD_KEYS * KEYS_OLD + 64];
    char path[MAX_PATH_TEXT];
    size_t size = KEYS_FIXED;
    PB_KEY key;
    uint32_t i;
    PB_STATUS status;

    memset(file, 0, sizeof(file));
    memcpy(file, "PAWKEYS1", 8);
    put32(file + 8, VERSION);
    memcpy(file + 16, repo->RepoId, 16);
    memcpy(file + 32, repo->KeyId, 8);
    put32(file + 40, repo->OldCount);
    if (keepslot)
    {
        put32(file + 12, get32(keepslot + 12));
        memcpy(file + 64, keepslot + 64, 80);
    }
    else if (code)
    {
        put32(file + 12, 1);
        if (!os_random(file + 64, 32))
            return PB_IO;
        code_key(code, file + 64, &key);
        if (!pb_seal(&key, 0, "slot", 4, repo->Key.b, PB_KEY_SIZE, file + 96))
            return PB_IO;
    }
    else
        memcpy(file + 96, repo->Key.b, PB_KEY_SIZE);

    if (!os_random(file + 144, 32))
        return PB_IO;
    sub_key(&repo->Key, "old keys", file + 144, &key);
    for (i = 0; i < repo->OldCount; i++)
    {
        memcpy(file + size, repo->Old[i].Id, 8);
        if (!pb_seal(&key, i, "old", 3, repo->Old[i].Key.b, PB_KEY_SIZE, file + size + 8))
            return PB_IO;
        size += KEYS_OLD;
    }
    pb_wipe(&key, sizeof(key));
    pb_hmac(repo->Key.b, PB_KEY_SIZE, file, size, NULL, 0, file + size);
    pb_sha256(file, size + 32, file + size + 32);
    size += 64;

    /* Twice, one after the other. Without this file the whole backup is gone. */
    snprintf(path, sizeof(path), "%s/keys-1.paw", repo->Path);
    status = write_file(repo, path, file, size);
    if (!status)
    {
        snprintf(path, sizeof(path), "%s/keys-2.paw", repo->Path);
        status = write_file(repo, path, file, size);
    }
    pb_wipe(file, sizeof(file));
    return status;
}

static PB_STATUS load_keys(const char *folder, int which, uint8_t **data, size_t *size)
{
    char path[MAX_PATH_TEXT];
    uint8_t hash[32];
    PB_STATUS status;

    snprintf(path, sizeof(path), "%s/keys-%d.paw", folder, which);
    status = read_file(path, 0, data, size);
    if (status)
        return status;
    if (*size >= KEYS_FIXED + 64 && !memcmp(*data, "PAWKEYS1", 8))
    {
        pb_sha256(*data, *size - 32, hash);
        if (!memcmp(hash, *data + *size - 32, 32))
        {
            if (get32(*data + 8) <= VERSION &&
                get32(*data + 40) <= MAX_OLD_KEYS && *size == KEYS_FIXED + 64 + get32(*data + 40) * KEYS_OLD)
                return PB_OK;
            status = PB_NEWER;
        }
    }
    free(*data);
    *data = NULL;
    return status ? status : PB_DAMAGED;
}

static PB_STATUS try_keys(PB_REPO *repo, const uint8_t *file, size_t size, const char *code, const PB_KEY *known)
{
    uint8_t hash[32], id[8];
    PB_KEY key;
    uint32_t i;
    int found = 0;

    if (!get32(file + 12))
    {
        memcpy(repo->Key.b, file + 96, PB_KEY_SIZE);
        found = 1;
    }
    if (!found && code)
    {
        code_key(code, file + 64, &key);
        found = pb_unseal(&key, 0, "slot", 4, file + 96, PB_KEY_SIZE, repo->Key.b);
    }
    if (!found && known)
    {
        repo->Key = *known;
        found = 1;
    }
    if (!found)
        return PB_WRONG_KEY;

    key_id(&repo->Key, id);
    if (memcmp(id, file + 32, 8))
        return get32(file + 12) ? PB_WRONG_KEY : PB_DAMAGED;
    pb_hmac(repo->Key.b, PB_KEY_SIZE, file, size - 64, NULL, 0, hash);
    if (memcmp(hash, file + size - 64, 32))
        return PB_DAMAGED;

    memcpy(repo->KeyId, id, 8);
    memcpy(repo->RepoId, file + 16, 16);
    repo->OldCount = get32(file + 40);
    sub_key(&repo->Key, "old keys", file + 144, &key);
    for (i = 0; i < repo->OldCount; i++)
    {
        const uint8_t *old = file + KEYS_FIXED + i * KEYS_OLD;
        memcpy(repo->Old[i].Id, old, 8);
        if (!pb_unseal(&key, i, "old", 3, old + 8, PB_KEY_SIZE, repo->Old[i].Key.b))
            return PB_DAMAGED;
    }
    return PB_OK;
}

int pb_exists(const char *path)
{
    uint8_t *data = NULL;
    size_t size;
    PB_STATUS status = load_keys(path, 1, &data, &size);
    if (status)
        status = load_keys(path, 2, &data, &size);
    free(data);
    return status == PB_OK || status == PB_NEWER;
}

PB_STATUS pb_read_id(const char *path, uint8_t id[16])
{
    uint8_t *data = NULL;
    size_t size;
    PB_STATUS status = load_keys(path, 1, &data, &size);
    if (status)
        status = load_keys(path, 2, &data, &size);
    if (!status)
        memcpy(id, data + 16, 16);
    free(data);
    return status;
}

PB_STATUS pb_is_locked(const char *path, int *locked)
{
    uint8_t *data = NULL;
    size_t size;
    PB_STATUS status = load_keys(path, 1, &data, &size);
    if (status)
        status = load_keys(path, 2, &data, &size);
    if (!status)
        *locked = get32(data + 12) != 0;
    free(data);
    return status;
}

/***** which chunk is where *****/

static CHUNK *find_chunk(PB_REPO *repo, const PB_ID *id)
{
    uint32_t i;
    if (!repo->ChunkRoom)
        return NULL;
    for (i = get32(id->b) & (repo->ChunkRoom - 1); repo->Chunks[i].Size; i = (i + 1) & (repo->ChunkRoom - 1))
        if (!memcmp(repo->Chunks[i].Id.b, id->b, PB_ID_SIZE))
            return &repo->Chunks[i];
    return NULL;
}

static CHUNK *add_chunk(PB_REPO *repo, const PB_ID *id)
{
    uint32_t i, j, room;
    CHUNK *bigger;

    if (repo->ChunkCount + repo->ChunkCount / 2 >= repo->ChunkRoom)
    {
        room = repo->ChunkRoom ? repo->ChunkRoom * 2 : 4096;
        bigger = calloc(room, sizeof(CHUNK));
        if (!bigger)
            return NULL;
        for (i = 0; i < repo->ChunkRoom; i++)
        {
            if (!repo->Chunks[i].Size)
                continue;
            for (j = get32(repo->Chunks[i].Id.b) & (room - 1); bigger[j].Size; j = (j + 1) & (room - 1))
                ;
            bigger[j] = repo->Chunks[i];
        }
        free(repo->Chunks);
        repo->Chunks = bigger;
        repo->ChunkRoom = room;
    }
    for (i = get32(id->b) & (repo->ChunkRoom - 1); repo->Chunks[i].Size; i = (i + 1) & (repo->ChunkRoom - 1))
        ;
    repo->Chunks[i].Id = *id;
    repo->ChunkCount++;
    return &repo->Chunks[i];
}

/* Forgets the chunks for which keep says no */
static PB_STATUS sift_chunks(PB_REPO *repo, int (*keep)(PB_REPO *, const CHUNK *, uint32_t), uint32_t value)
{
    CHUNK *old = repo->Chunks, *chunk;
    uint32_t i, room = repo->ChunkRoom, count = repo->ChunkCount;

    if (!room)
        return PB_OK;
    repo->Chunks = calloc(room, sizeof(CHUNK));
    if (!repo->Chunks)
    {
        repo->Chunks = old;
        return PB_NOMEM;
    }
    repo->ChunkCount = 0;
    for (i = 0; i < room; i++)
    {
        if (!old[i].Size || !keep(repo, &old[i], value))
            continue;
        chunk = add_chunk(repo, &old[i].Id);    /* never has to grow */
        *chunk = old[i];
    }
    if (repo->ChunkCount != count)
        repo->IndexStale = 1;
    free(old);
    return PB_OK;
}

static int not_in_pack(PB_REPO *repo, const CHUNK *chunk, uint32_t pack)
{
    (void)repo;
    return chunk->Pack != pack;
}

static PACK *find_pack(PB_REPO *repo, uint32_t number)
{
    uint32_t low = 0, high = repo->PackCount;
    while (low < high)
    {
        uint32_t middle = low + (high - low) / 2;
        if (repo->Packs[middle].Number == number)
            return &repo->Packs[middle];
        if (repo->Packs[middle].Number < number)
            low = middle + 1;
        else
            high = middle;
    }
    return NULL;
}

/* Numbers only go up, except while the folder is read */
static PACK *add_pack(PB_REPO *repo, uint32_t number)
{
    PACK *pack;
    if (repo->PackCount == repo->PackRoom)
    {
        uint32_t room = repo->PackRoom ? repo->PackRoom * 2 : 64;
        PACK *bigger = realloc(repo->Packs, room * sizeof(PACK));
        if (!bigger)
            return NULL;
        repo->Packs = bigger;
        repo->PackRoom = room;
    }
    pack = &repo->Packs[repo->PackCount++];
    memset(pack, 0, sizeof(*pack));
    pack->Number = number;
    if (number >= repo->NextPack)
        repo->NextPack = number + 1;
    return pack;
}

static void close_reading(PB_REPO *repo)
{
    if (repo->Reading)
        os_close(repo->Reading);
    repo->Reading = NULL;
    repo->ReadingPack = NO_PACK;
    repo->WindowSize = 0;
}

static void drop_pack(PB_REPO *repo, uint32_t number)
{
    PACK *pack = find_pack(repo, number);
    if (repo->ReadingPack == number)
        close_reading(repo);
    if (pack)
    {
        size_t rest = repo->PackCount - (pack - repo->Packs) - 1;
        memmove(pack, pack + 1, rest * sizeof(PACK));
        repo->PackCount--;
        repo->IndexStale = 1;
    }
}

/* Entries of one pack go into the table. An older copy of the same chunk stays, unless it is in a pack with an old key. */
static PB_STATUS add_entries(PB_REPO *repo, uint32_t number, const uint8_t *list, uint32_t count, uint64_t packsize)
{
    uint64_t offset = PACK_HEADER;
    uint32_t i;

    for (i = 0; i < count; i++, list += PACK_ENTRY)
    {
        PB_ID id;
        CHUNK *chunk;
        uint32_t stored = get32(list + 32), size = get32(list + 36);

        memcpy(id.b, list, PB_ID_SIZE);
        if (!size || size > PB_MAX_CHUNK || offset + stored + PB_TAG_SIZE > packsize)
            return PB_DAMAGED;
        chunk = find_chunk(repo, &id);
        if (!chunk)
        {
            chunk = add_chunk(repo, &id);
            if (!chunk)
                return PB_NOMEM;
        }
        chunk->Pack = number;
        chunk->Offset = (uint32_t)offset;
        chunk->Stored = stored;
        chunk->Size = size;
        chunk->Flags = get32(list + 40);
        chunk->Used = 0;
        offset += stored + PB_TAG_SIZE;
    }
    return PB_OK;
}

/* Header and footer of a pack. *list has to be freed. */
static PB_STATUS read_pack_list(PB_REPO *repo, PACK *pack, OS_FILE *file, PB_KEY *key, uint8_t **list, uint32_t *count)
{
    uint8_t header[PACK_HEADER], trailer[PACK_TRAILER], *sealed;
    const PB_KEY *master;
    uint64_t size = os_size(file);
    uint32_t listsize;
    PB_STATUS status;
    int good;

    *list = NULL;
    if (size < PACK_HEADER + PB_TAG_SIZE + PACK_TRAILER || size > 0xffffffffu)
        return PB_DAMAGED;
    status = os_read(file, 0, header, sizeof(header));
    if (!status)
        status = os_read(file, size - PACK_TRAILER, trailer, sizeof(trailer));
    if (status)
        return status;
    if (memcmp(header, "PAWPACK1", 8) || memcmp(trailer, "PAWEND01", 8))
        return PB_DAMAGED;
    if (get32(header + 8) > VERSION)
        return PB_NEWER;
    *count = get32(trailer + 8);
    if (*count > (size - PACK_HEADER) / PACK_ENTRY)
        return PB_DAMAGED;
    listsize = *count * PACK_ENTRY;
    if ((uint64_t)listsize + PB_TAG_SIZE + PACK_TRAILER + PACK_HEADER > size)
        return PB_DAMAGED;
    master = find_key(repo, header + 16);
    if (!master)
        return PB_DAMAGED;

    sealed = malloc(listsize + PB_TAG_SIZE);
    *list = malloc(listsize + 1);
    if (!sealed || !*list)
        status = PB_NOMEM;
    else
        status = os_read(file, size - PACK_TRAILER - PB_TAG_SIZE - listsize, sealed, listsize + PB_TAG_SIZE);
    if (!status)
    {
        sub_key(master, "pack", header + 24, key);
        good = pb_unseal(key, FOOTER_NUMBER, header, PACK_HEADER, sealed, listsize, *list);
        if (!good)
            status = PB_DAMAGED;
    }
    free(sealed);
    if (status)
    {
        free(*list);
        *list = NULL;
        return status;
    }
    memcpy(pack->KeyId, header + 16, 8);
    memcpy(pack->Salt, header + 24, 32);
    pack->Size = size;
    pack->Count = *count;
    return PB_OK;
}

/***** packs *****/

static PB_STATUS begin_pack(PB_REPO *repo)
{
    if (!repo->Open)
    {
        repo->OpenRoom = PACK_HEADER + PACK_ROOM + PB_MAX_CHUNK + 65536;
        repo->Open = malloc(repo->OpenRoom);
        if (!repo->Open)
            return PB_NOMEM;
    }
    if (!os_random(repo->OpenSalt, 32))
        return PB_IO;
    memset(repo->Open, 0, PACK_HEADER);
    memcpy(repo->Open, "PAWPACK1", 8);
    put32(repo->Open + 8, VERSION);
    memcpy(repo->Open + 16, repo->KeyId, 8);
    memcpy(repo->Open + 24, repo->OpenSalt, 32);
    sub_key(&repo->Key, "pack", repo->OpenSalt, &repo->OpenKey);
    repo->OpenSize = PACK_HEADER;
    repo->OpenCount = 0;
    return PB_OK;
}

/* Puts one piece that is pressed already into the open pack */
static PB_STATUS add_to_pack(PB_REPO *repo, const PB_ID *id, const uint8_t *stored, uint32_t storedsize, uint32_t size, uint32_t flags)
{
    uint8_t *entry;
    PB_STATUS status;

    if (!repo->OpenCount)
    {
        status = begin_pack(repo);
        if (status)
            return status;
    }
    if (repo->OpenCount == repo->OpenListRoom)
    {
        uint32_t room = repo->OpenListRoom ? repo->OpenListRoom * 2 : 1024;
        uint8_t *bigger = realloc(repo->OpenList, room * PACK_ENTRY);
        if (!bigger)
            return PB_NOMEM;
        repo->OpenList = bigger;
        repo->OpenListRoom = room;
    }
    /* The place in the pack is the number, it never comes twice */
    if (!pb_seal(&repo->OpenKey, repo->OpenSize, NULL, 0, stored, storedsize, repo->Open + repo->OpenSize))
        return PB_IO;
    entry = repo->OpenList + repo->OpenCount * PACK_ENTRY;
    memcpy(entry, id->b, PB_ID_SIZE);
    put32(entry + 32, storedsize);
    put32(entry + 36, size);
    put32(entry + 40, flags);
    repo->OpenCount++;
    repo->OpenSize += storedsize + PB_TAG_SIZE;
    return PB_OK;
}

static PB_STATUS end_pack(PB_REPO *repo)
{
    char path[MAX_PATH_TEXT];
    uint32_t listsize = repo->OpenCount * PACK_ENTRY, number = repo->NextPack, offset = PACK_HEADER, i;
    uint32_t size = repo->OpenSize;
    uint8_t *out;
    PACK *pack;
    PB_STATUS status;

    if (!repo->OpenCount)
        return PB_OK;
    if ((uint64_t)size + listsize + PB_TAG_SIZE + PACK_TRAILER > repo->OpenRoom)
    {
        uint32_t room = size + listsize + PB_TAG_SIZE + PACK_TRAILER;
        out = realloc(repo->Open, room);
        if (!out)
            return PB_NOMEM;
        repo->Open = out;
        repo->OpenRoom = room;
    }
    out = repo->Open + size;
    if (!pb_seal(&repo->OpenKey, FOOTER_NUMBER, repo->Open, PACK_HEADER, repo->OpenList, listsize, out))
        return PB_IO;
    out += listsize + PB_TAG_SIZE;
    memset(out, 0, PACK_TRAILER);
    memcpy(out, "PAWEND01", 8);
    put32(out + 8, repo->OpenCount);
    size = (uint32_t)(out + PACK_TRAILER - repo->Open);

    snprintf(path, sizeof(path), "%s/data/%02x", repo->Path, (unsigned)(number & 0xff));
    status = os_mkdir(path);
    if (status)
        return status;
    pack_path(repo, number, "paw", path);
    status = write_file(repo, path, repo->Open, size);
    if (status)
        return status;

    pack = add_pack(repo, number);
    if (!pack)
        return PB_NOMEM;
    pack->Size = size;
    pack->Count = repo->OpenCount;
    memcpy(pack->KeyId, repo->KeyId, 8);
    memcpy(pack->Salt, repo->OpenSalt, 32);

    for (i = 0; i < repo->OpenCount; i++)
    {
        const uint8_t *entry = repo->OpenList + i * PACK_ENTRY;
        PB_ID id;
        CHUNK *chunk;

        memcpy(id.b, entry, PB_ID_SIZE);
        chunk = find_chunk(repo, &id);
        if (chunk)
        {
            chunk->Pack = number;
            chunk->Offset = offset;
            chunk->Stored = get32(entry + 32);
            chunk->Flags = get32(entry + 40);
        }
        offset += get32(entry + 32) + PB_TAG_SIZE;
    }
    repo->OpenCount = 0;
    repo->OpenSize = 0;
    repo->IndexStale = 1;
    return PB_OK;
}

PB_STATUS pb_put(PB_REPO *repo, const void *data, uint32_t size, PB_ID *id)
{
    CHUNK *chunk;
    const uint8_t *stored = data;
    uint32_t storedsize = size, flags = 0, offset;
    size_t pressed;
    PB_STATUS status;

    if (!size || size > PB_MAX_CHUNK)
        return PB_DAMAGED;
    pb_sha256(data, size, id->b);
    if (find_chunk(repo, id))
        return PB_OK;

    if (!need_scratch(repo, ZSTD_compressBound(PB_MAX_CHUNK)))
        return PB_NOMEM;
    pressed = ZSTD_compressCCtx(repo->Press, repo->Scratch, repo->ScratchRoom, data, size, 3);
    if (!ZSTD_isError(pressed) && pressed < size - size / 32)
    {
        stored = repo->Scratch;
        storedsize = (uint32_t)pressed;
        flags = FLAG_ZSTD;
    }
    offset = repo->OpenCount ? repo->OpenSize : PACK_HEADER;
    status = add_to_pack(repo, id, stored, storedsize, size, flags);
    if (status)
        return status;
    chunk = add_chunk(repo, id);
    if (!chunk)
        return PB_NOMEM;
    chunk->Pack = NO_PACK;
    chunk->Offset = offset;
    chunk->Stored = storedsize;
    chunk->Size = size;
    chunk->Flags = flags;
    chunk->Used = 0;
    if (repo->OpenSize >= PACK_HEADER + PACK_ROOM)
        return end_pack(repo);
    return PB_OK;
}

int pb_has(PB_REPO *repo, const PB_ID *id)
{
    return find_chunk(repo, id) != NULL;
}

static PB_STATUS unpress(PB_REPO *repo, const PB_ID *id, const uint8_t *stored, uint32_t storedsize, uint32_t flags,
                         void *data, uint32_t size)
{
    uint8_t hash[32];

    if (flags & FLAG_ZSTD)
    {
        if (ZSTD_decompressDCtx(repo->Unpress, data, size, stored, storedsize) != size)
            return PB_DAMAGED;
    }
    else if (storedsize == size)
        memcpy(data, stored, size);
    else
        return PB_DAMAGED;
    pb_sha256(data, size, hash);
    return memcmp(hash, id->b, PB_ID_SIZE) ? PB_DAMAGED : PB_OK;
}

static PB_STATUS open_reading(PB_REPO *repo, uint32_t number)
{
    char path[MAX_PATH_TEXT];
    PACK *pack = find_pack(repo, number);
    const PB_KEY *master;
    PB_STATUS status;

    if (repo->ReadingPack == number)
        return PB_OK;
    close_reading(repo);
    if (!pack)
        return PB_NOT_FOUND;
    master = find_key(repo, pack->KeyId);
    if (!master)
        return PB_DAMAGED;
    pack_path(repo, number, "paw", path);
    status = os_open(path, 0, &repo->Reading);
    if (status)
    {
        repo->Reading = NULL;
        return status;
    }
    sub_key(master, "pack", pack->Salt, &repo->ReadingKey);
    repo->ReadingPack = number;
    return PB_OK;
}

/* Reads from the pack that is open, a good bit ahead, because pieces of a file lie behind each other */
static PB_STATUS read_window(PB_REPO *repo, uint64_t offset, uint32_t size, const uint8_t **data)
{
    uint64_t whole = os_size(repo->Reading);
    uint32_t want;
    PB_STATUS status;

    if (offset + size > whole)
        return PB_DAMAGED;
    if (offset < repo->WindowAt || offset + size > repo->WindowAt + repo->WindowSize)
    {
        want = size > WINDOW ? size : WINDOW;
        if (want > whole - offset)
            want = (uint32_t)(whole - offset);
        repo->WindowSize = 0;
        status = os_read(repo->Reading, offset, repo->Window, want);
        if (status && want != size)
            status = os_read(repo->Reading, offset, repo->Window, want = size);
        if (status)
            return status;
        repo->WindowAt = offset;
        repo->WindowSize = want;
    }
    *data = repo->Window + (offset - repo->WindowAt);
    return PB_OK;
}

PB_STATUS pb_get(PB_REPO *repo, const PB_ID *id, void *data, uint32_t room, uint32_t *size)
{
    CHUNK *chunk = find_chunk(repo, id);
    const uint8_t *sealed;
    PB_STATUS status;

    if (!chunk)
        return PB_NOT_FOUND;
    if (chunk->Size > room)
        return PB_DAMAGED;
    if (!need_scratch(repo, ZSTD_compressBound(PB_MAX_CHUNK)))
        return PB_NOMEM;
    if (chunk->Stored > repo->ScratchRoom)
        return PB_DAMAGED;

    if (chunk->Pack == NO_PACK)
    {
        if (!pb_unseal(&repo->OpenKey, chunk->Offset, NULL, 0, repo->Open + chunk->Offset, chunk->Stored, repo->Scratch))
            return PB_DAMAGED;
    }
    else
    {
        status = open_reading(repo, chunk->Pack);
        if (status)
            return status;
        status = read_window(repo, chunk->Offset, chunk->Stored + PB_TAG_SIZE, &sealed);
        if (status)
            return status;
        if (!pb_unseal(&repo->ReadingKey, chunk->Offset, NULL, 0, sealed, chunk->Stored, repo->Scratch))
            return PB_DAMAGED;
    }
    status = unpress(repo, id, repo->Scratch, chunk->Stored, chunk->Flags, data, chunk->Size);
    if (!status)
        *size = chunk->Size;
    return status;
}

/***** the index: a copy of all footers, so opening is quick. It can always be made again. *****/

static void index_path(PB_REPO *repo, char *path)
{
    snprintf(path, MAX_PATH_TEXT, "%s/index.paw", repo->Path);
}

/* Before a pack goes away, so that an old index can never speak for a new pack with the same number */
static PB_STATUS forget_index(PB_REPO *repo)
{
    char path[MAX_PATH_TEXT];
    PB_STATUS status;

    index_path(repo, path);
    status = os_delete(path);
    repo->IndexStale = 1;
    return status == PB_NOT_FOUND ? PB_OK : status;
}

#define INDEX_PACK 56

static int by_place(const void *a, const void *b)
{
    const CHUNK *x = *(CHUNK * const *)a, *y = *(CHUNK * const *)b;
    if (x->Pack != y->Pack)
        return x->Pack < y->Pack ? -1 : 1;
    return x->Offset < y->Offset ? -1 : x->Offset > y->Offset;
}

/* Packs: number, size, key, salt, how many pieces. Pieces: like in a footer, and the offset. */
static PB_STATUS write_index(PB_REPO *repo)
{
    char path[MAX_PATH_TEXT];
    size_t size = 8 + (size_t)repo->PackCount * INDEX_PACK + (size_t)repo->ChunkCount * (PACK_ENTRY + 4);
    uint8_t *data, *out;
    CHUNK **sorted;
    uint32_t i, j = 0, count = 0, inpack;
    PB_STATUS status;

    if (!repo->IndexStale)
        return PB_OK;
    if (size > (1u << 30) - 4096)
        return PB_OK;       /* works without it, only slower */
    data = malloc(size);
    sorted = malloc((repo->ChunkCount + 1) * sizeof(*sorted));
    if (!data || !sorted)
    {
        free(data);
        free(sorted);
        return PB_NOMEM;
    }
    for (i = 0; i < repo->ChunkRoom; i++)
        if (repo->Chunks[i].Size && repo->Chunks[i].Pack != NO_PACK)
            sorted[count++] = &repo->Chunks[i];
    qsort(sorted, count, sizeof(*sorted), by_place);

    put32(data, repo->PackCount);
    put32(data + 4, repo->NextPack);
    out = data + 8;
    for (i = 0; i < repo->PackCount; i++)
    {
        PACK *pack = &repo->Packs[i];
        uint8_t *head = out;
        put32(head, pack->Number);
        put64(head + 4, pack->Size);
        memcpy(head + 12, pack->KeyId, 8);
        memcpy(head + 20, pack->Salt, 32);
        out += INDEX_PACK;
        while (j < count && sorted[j]->Pack < pack->Number)
            j++;
        for (inpack = 0; j < count && sorted[j]->Pack == pack->Number; j++, inpack++)
        {
            memcpy(out, sorted[j]->Id.b, PB_ID_SIZE);
            put32(out + 32, sorted[j]->Stored);
            put32(out + 36, sorted[j]->Size);
            put32(out + 40, sorted[j]->Flags);
            put32(out + 44, sorted[j]->Offset);
            out += PACK_ENTRY + 4;
        }
        put32(head + 52, inpack);
    }
    free(sorted);
    index_path(repo, path);
    status = write_sealed(repo, path, "PAWINDEX", data, out - data);
    free(data);
    if (!status)
        repo->IndexStale = 0;
    return status;
}

typedef struct
{
    PB_REPO *Repo;
    uint32_t Folder;
    struct { uint32_t Number; uint64_t Size; } *Found;
    uint32_t Count, Room;
    int Trouble;
} FINDING;

static void found_pack(void *context, const char *name, uint64_t size, int isdir)
{
    FINDING *finding = context;
    char path[MAX_PATH_TEXT];
    unsigned long number;
    char *end;

    if (isdir)
        return;
    number = strtoul(name, &end, 16);
    if (end != name + 8)
        return;
    if (!strcmp(end, ".paw.tmp"))
    {
        /* the power went while it was written */
        snprintf(path, sizeof(path), "%s/data/%02x/%s", finding->Repo->Path, (unsigned)finding->Folder, name);
        os_delete(path);
        return;
    }
    if (strcmp(end, ".paw") || (number & 0xff) != finding->Folder)
        return;
    if (finding->Count == finding->Room)
    {
        uint32_t room = finding->Room ? finding->Room * 2 : 256;
        void *bigger = realloc(finding->Found, room * sizeof(*finding->Found));
        if (!bigger)
        {
            finding->Trouble = 1;
            return;
        }
        finding->Found = bigger;
        finding->Room = room;
    }
    finding->Found[finding->Count].Number = (uint32_t)number;
    finding->Found[finding->Count++].Size = size;
}

static int by_number(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static PB_STATUS load_packs(PB_REPO *repo)
{
    char path[MAX_PATH_TEXT];
    FINDING finding = { 0 };
    uint8_t *index = NULL, *at = NULL, *end = NULL;
    size_t indexsize = 0;
    uint32_t indexed = 0, i, j;
    PB_STATUS status;

    finding.Repo = repo;
    for (finding.Folder = 0; finding.Folder < 256; finding.Folder++)
    {
        snprintf(path, sizeof(path), "%s/data/%02x", repo->Path, (unsigned)finding.Folder);
        status = os_list(path, found_pack, &finding);
        if (status == PB_OK && finding.Trouble)
            status = PB_NOMEM;
        if (status && status != PB_NOT_FOUND)
        {
            free(finding.Found);
            return status;
        }
    }
    qsort(finding.Found, finding.Count, sizeof(*finding.Found), by_number);

    index_path(repo, path);
    if (read_sealed(repo, path, "PAWINDEX", &index, &indexsize, NULL) == PB_OK && indexsize >= 8)
    {
        indexed = get32(index);
        repo->NextPack = get32(index + 4);
        at = index + 8;
        end = index + indexsize;
    }

    status = PB_OK;
    repo->IndexStale = 0;
    for (i = 0; i < finding.Count && !status; i++)
    {
        uint32_t number = finding.Found[i].Number, count = 0;
        PACK *pack;

        /* the index has them in the same order */
        while (indexed && at + INDEX_PACK <= end && get32(at) < number)
        {
            at += INDEX_PACK + (size_t)get32(at + 52) * (PACK_ENTRY + 4);
            indexed--;
            repo->IndexStale = 1;
        }

        pack = add_pack(repo, number);
        if (!pack)
        {
            status = PB_NOMEM;
            break;
        }
        if (indexed && at + INDEX_PACK <= end && get32(at) == number && get64(at + 4) == finding.Found[i].Size &&
            (size_t)get32(at + 52) * (PACK_ENTRY + 4) <= (size_t)(end - at - INDEX_PACK))
        {
            count = get32(at + 52);
            pack->Size = get64(at + 4);
            pack->Count = count;
            memcpy(pack->KeyId, at + 12, 8);
            memcpy(pack->Salt, at + 20, 32);
            at += INDEX_PACK;
            for (j = 0; j < count && !status; j++, at += PACK_ENTRY + 4)
            {
                PB_ID id;
                CHUNK *chunk;
                memcpy(id.b, at, PB_ID_SIZE);
                if (!get32(at + 36))
                    continue;
                chunk = find_chunk(repo, &id);
                if (!chunk && !(chunk = add_chunk(repo, &id)))
                {
                    status = PB_NOMEM;
                    break;
                }
                chunk->Pack = number;
                chunk->Stored = get32(at + 32);
                chunk->Size = get32(at + 36);
                chunk->Flags = get32(at + 40);
                chunk->Offset = get32(at + 44);
                chunk->Used = 0;
            }
            indexed--;
        }
        else
        {
            OS_FILE *file;
            PB_KEY key;
            uint8_t *list = NULL;

            repo->IndexStale = 1;
            pack_path(repo, number, "paw", path);
            status = os_open(path, 0, &file);
            if (!status)
            {
                status = read_pack_list(repo, pack, file, &key, &list, &count);
                pb_wipe(&key, sizeof(key));
                os_close(file);
            }
            if (!status)
                status = add_entries(repo, number, list, count, pack->Size);
            free(list);
            if (status && status != PB_NOMEM)
            {
                /* One bad pack must not keep the others from being used */
                repo->Damaged++;
                status = sift_chunks(repo, not_in_pack, number);
                drop_pack(repo, number);
            }
        }
    }
    if (indexed)
        repo->IndexStale = 1;
    free(index);
    free(finding.Found);
    return status;
}

/***** opening and closing *****/

static void *zstd_alloc(void *context, size_t size) { (void)context; return malloc(size); }
static void zstd_free(void *context, void *memory) { (void)context; free(memory); }

static PB_REPO *new_repo(const char *path)
{
    static const ZSTD_customMem memory = { zstd_alloc, zstd_free, NULL };
    PB_REPO *repo = calloc(1, sizeof(*repo));
    if (!repo)
        return NULL;
    snprintf(repo->Path, sizeof(repo->Path), "%s", path);
    repo->ReadingPack = NO_PACK;
    repo->Press = ZSTD_createCCtx_advanced(memory);
    repo->Unpress = ZSTD_createDCtx_advanced(memory);
    repo->Window = malloc(ZSTD_compressBound(PB_MAX_CHUNK) + PB_TAG_SIZE + WINDOW);
    if (!repo->Press || !repo->Unpress || !repo->Window || strlen(path) >= sizeof(repo->Path))
    {
        pb_close(repo);
        return NULL;
    }
    return repo;
}

void pb_close(PB_REPO *repo)
{
    if (!repo)
        return;
    close_reading(repo);
    if (repo->Lock)
        os_close(repo->Lock);
    ZSTD_freeCCtx(repo->Press);
    ZSTD_freeDCtx(repo->Unpress);
    free(repo->Window);
    free(repo->Scratch);
    free(repo->Open);
    free(repo->OpenList);
    free(repo->Packs);
    free(repo->Chunks);
    pb_wipe(repo, sizeof(*repo));
    free(repo);
}

static PB_STATUS take_lock(PB_REPO *repo)
{
    char path[MAX_PATH_TEXT];
    PB_STATUS status;

    snprintf(path, sizeof(path), "%s/in-use", repo->Path);
    status = os_lock(path, &repo->Lock);
    if (status)
        repo->Lock = NULL;
    return status;
}

PB_STATUS pb_create(const char *path, const char *code, PB_REPO **result)
{
    char folder[MAX_PATH_TEXT];
    PB_REPO *repo;
    PB_STATUS status;

    *result = NULL;
    if (pb_exists(path))
        return PB_BUSY;
    repo = new_repo(path);
    if (!repo)
        return PB_NOMEM;
    status = os_mkdir(path);
    if (!status)
        status = take_lock(repo);
    snprintf(folder, sizeof(folder), "%s/data", path);
    if (!status)
        status = os_mkdir(folder);
    snprintf(folder, sizeof(folder), "%s/days", path);
    if (!status)
        status = os_mkdir(folder);
    if (!status && (!os_random(repo->Key.b, PB_KEY_SIZE) || !os_random(repo->RepoId, 16)))
        status = PB_IO;
    if (!status)
    {
        key_id(&repo->Key, repo->KeyId);
        status = write_keys(repo, code, NULL);
    }
    if (status)
        pb_close(repo);
    else
        *result = repo;
    return status;
}

PB_STATUS pb_open(const char *path, const char *code, const PB_KEY *key, PB_REPO **result)
{
    PB_REPO *repo;
    uint8_t *files[2] = { NULL, NULL };
    size_t sizes[2] = { 0, 0 };
    PB_STATUS loaded[2], status = PB_NOT_FOUND;
    int i, used = -1;

    *result = NULL;
    repo = new_repo(path);
    if (!repo)
        return PB_NOMEM;
    for (i = 0; i < 2; i++)
        loaded[i] = load_keys(path, i + 1, &files[i], &sizes[i]);

    /* The second one is a little older if the power went between the two */
    for (i = 0; i < 2 && used < 0; i++)
    {
        PB_STATUS now = loaded[i] ? loaded[i] : try_keys(repo, files[i], sizes[i], code, key);
        if (now == PB_OK)
            used = i;
        else if (status == PB_NOT_FOUND || now == PB_WRONG_KEY)
            status = now;
    }
    if (used >= 0)
    {
        status = take_lock(repo);
        if (!status)
            status = load_packs(repo);
        if (!status && (loaded[0] || loaded[1] || sizes[0] != sizes[1] || memcmp(files[0], files[1], sizes[0])))
            write_keys(repo, NULL, files[used]);    /* a disk that can only be read is fine too */
    }
    free(files[0]);
    free(files[1]);
    if (status)
        pb_close(repo);
    else
        *result = repo;
    return status;
}

const PB_KEY *pb_key(PB_REPO *repo) { return &repo->Key; }
const uint8_t *pb_repo_id(PB_REPO *repo) { return repo->RepoId; }
uint32_t pb_damaged_packs(PB_REPO *repo) { return repo->Damaged; }
int pb_rekey_pending(PB_REPO *repo) { return repo->OldCount != 0; }
uint64_t pb_written(PB_REPO *repo) { return repo->Written; }

PB_STATUS pb_flush(PB_REPO *repo)
{
    PB_STATUS status = end_pack(repo);
    return status ? status : write_index(repo);
}

/***** days *****/

static void day_path(PB_REPO *repo, const char *name, char *path)
{
    snprintf(path, MAX_PATH_TEXT, "%s/days/%s.paw", repo->Path, name);
}

#define DAY_FIXED (40 + 8 + 200 + 64 + 6 * 4 + 2 * 8 + 4)

PB_STATUS pb_day_write(PB_REPO *repo, const PB_DAY *day)
{
    char path[MAX_PATH_TEXT];
    size_t size = DAY_FIXED + (size_t)day->IdCount * PB_ID_SIZE;
    uint8_t *data = calloc(1, size), *p = data;
    PB_STATUS status;

    if (!data)
        return PB_NOMEM;
    /* A day must never be there before its files are */
    status = pb_flush(repo);
    if (!status)
    {
        memcpy(p, day->Name, 40); p += 40;
        put64(p, day->Time); p += 8;
        memcpy(p, day->Title, 200); p += 200;
        memcpy(p, day->Computer, 64); p += 64;
        put32(p, day->Files); put32(p + 4, day->Folders); put32(p + 8, day->Skipped);
        put32(p + 12, day->Photos); put32(p + 16, day->Documents); put32(p + 20, day->Programs); p += 24;
        put64(p, day->Bytes); put64(p + 8, day->Added); p += 16;
        put32(p, day->IdCount); p += 4;
        if (day->IdCount)
            memcpy(p, day->Ids, (size_t)day->IdCount * PB_ID_SIZE);
        day_path(repo, day->Name, path);
        status = write_sealed(repo, path, "PAWDAY01", data, size);
    }
    free(data);
    return status;
}

static PB_STATUS read_day(PB_REPO *repo, const char *name, PB_DAY *day, uint8_t keyid[8])
{
    char path[MAX_PATH_TEXT];
    uint8_t *data, *p;
    size_t size;
    PB_STATUS status;

    memset(day, 0, sizeof(*day));
    day_path(repo, name, path);
    status = read_sealed(repo, path, "PAWDAY01", &data, &size, keyid);
    if (status)
        return status;
    p = data;
    if (size < DAY_FIXED || size != DAY_FIXED + (size_t)get32(data + DAY_FIXED - 4) * PB_ID_SIZE)
        status = PB_DAMAGED;
    else
    {
        memcpy(day->Name, p, 40); day->Name[39] = 0; p += 40;
        day->Time = get64(p); p += 8;
        memcpy(day->Title, p, 200); day->Title[199] = 0; p += 200;
        memcpy(day->Computer, p, 64); day->Computer[63] = 0; p += 64;
        day->Files = get32(p); day->Folders = get32(p + 4); day->Skipped = get32(p + 8);
        day->Photos = get32(p + 12); day->Documents = get32(p + 16); day->Programs = get32(p + 20); p += 24;
        day->Bytes = get64(p); day->Added = get64(p + 8); p += 16;
        day->IdCount = get32(p); p += 4;
        day->Ids = malloc((size_t)day->IdCount * PB_ID_SIZE + 1);
        if (!day->Ids)
            status = PB_NOMEM;
        else
            memcpy(day->Ids, p, (size_t)day->IdCount * PB_ID_SIZE);
        if (!status && strcmp(day->Name, name))
        {
            status = PB_DAMAGED;
            pb_day_free(day);
        }
    }
    free(data);
    return status;
}

PB_STATUS pb_day_read(PB_REPO *repo, const char *name, PB_DAY *day)
{
    return read_day(repo, name, day, NULL);
}

void pb_day_free(PB_DAY *day)
{
    free(day->Ids);
    day->Ids = NULL;
    day->IdCount = 0;
}

PB_STATUS pb_day_delete(PB_REPO *repo, const char *name)
{
    char path[MAX_PATH_TEXT];
    day_path(repo, name, path);
    return os_delete(path);
}

typedef struct { PB_REPO *Repo; char (*Names)[40]; uint32_t Count, Room; int Trouble; } DAYS;

static void found_day(void *context, const char *name, uint64_t size, int isdir)
{
    DAYS *days = context;
    size_t length = strlen(name);

    (void)size;
    if (isdir || length < 5)
        return;
    if (length > 8 && !strcmp(name + length - 8, ".paw.tmp"))
    {
        char path[MAX_PATH_TEXT];
        snprintf(path, sizeof(path), "%s/days/%s", days->Repo->Path, name);
        os_delete(path);
        return;
    }
    if (length - 4 >= 40 || strcmp(name + length - 4, ".paw"))
        return;
    if (days->Count == days->Room)
    {
        uint32_t room = days->Room ? days->Room * 2 : 64;
        void *bigger = realloc(days->Names, room * 40);
        if (!bigger)
        {
            days->Trouble = 1;
            return;
        }
        days->Names = bigger;
        days->Room = room;
    }
    memset(days->Names[days->Count], 0, 40);
    memcpy(days->Names[days->Count++], name, length - 4);
}

static int by_name(const void *a, const void *b) { return strcmp(a, b); }

PB_STATUS pb_day_list(PB_REPO *repo, char (**names)[40], uint32_t *count)
{
    char path[MAX_PATH_TEXT];
    DAYS days = { 0 };
    PB_STATUS status;

    days.Repo = repo;
    snprintf(path, sizeof(path), "%s/days", repo->Path);
    status = os_list(path, found_day, &days);
    if (!status && days.Trouble)
        status = PB_NOMEM;
    if (status)
    {
        free(days.Names);
        days.Names = NULL;
        days.Count = 0;
    }
    else if (days.Count)
        qsort(days.Names, days.Count, 40, by_name);
    *names = days.Names;
    *count = days.Count;
    return status;
}

/***** keeping house *****/

static void mark(PB_REPO *repo, const uint8_t *ids, uint32_t count, uint32_t *missing)
{
    for (; count; count--, ids += PB_ID_SIZE)
    {
        PB_ID id;
        CHUNK *chunk;
        memcpy(id.b, ids, PB_ID_SIZE);
        chunk = find_chunk(repo, &id);
        if (chunk)
            chunk->Used = 1;
        else
            (*missing)++;
    }
}

/* Moves the pieces of a pack that are (or used to be) in the table to the pack that is open now, with the newest key.
 * all is 0: only those that are in use */
static PB_STATUS move_pack(PB_REPO *repo, uint32_t number, int all)
{
    char path[MAX_PATH_TEXT];
    PACK *pack = find_pack(repo, number), copy;
    OS_FILE *file;
    PB_KEY key;
    uint8_t *list = NULL, *sealed;
    uint32_t count, i;
    uint64_t offset = PACK_HEADER;
    PB_STATUS status;

    if (!pack)
        return PB_NOT_FOUND;
    copy = *pack;
    if (!need_scratch(repo, ZSTD_compressBound(PB_MAX_CHUNK)))
        return PB_NOMEM;
    pack_path(repo, number, "paw", path);
    status = os_open(path, 0, &file);
    if (status)
        return status;
    sealed = malloc(ZSTD_compressBound(PB_MAX_CHUNK) + PB_TAG_SIZE);
    if (!sealed)
        status = PB_NOMEM;
    else
        status = read_pack_list(repo, &copy, file, &key, &list, &count);

    for (i = 0; !status && i < count; i++)
    {
        const uint8_t *entry = list + i * PACK_ENTRY;
        uint32_t stored = get32(entry + 32), place;
        PB_ID id;
        CHUNK *chunk;

        memcpy(id.b, entry, PB_ID_SIZE);
        chunk = find_chunk(repo, &id);
        if (stored > ZSTD_compressBound(PB_MAX_CHUNK))
            status = PB_DAMAGED;
        else if (chunk && chunk->Pack == number && (all || chunk->Used))
        {
            status = os_read(file, offset, sealed, stored + PB_TAG_SIZE);
            if (!status && !pb_unseal(&key, (uint32_t)offset, NULL, 0, sealed, stored, repo->Scratch))
                status = PB_DAMAGED;
            if (!status)
            {
                place = repo->OpenCount ? repo->OpenSize : PACK_HEADER;
                status = add_to_pack(repo, &id, repo->Scratch, stored, chunk->Size, chunk->Flags);
                if (!status)
                {
                    chunk->Pack = NO_PACK;
                    chunk->Offset = place;
                }
            }
            if (!status && repo->OpenSize >= PACK_HEADER + PACK_ROOM)
                status = end_pack(repo);
        }
        offset += (uint64_t)stored + PB_TAG_SIZE;
    }
    pb_wipe(&key, sizeof(key));
    free(list);
    free(sealed);
    os_close(file);
    return status;
}

static PB_STATUS delete_pack(PB_REPO *repo, uint32_t number)
{
    char path[MAX_PATH_TEXT];
    PB_STATUS status;

    drop_pack(repo, number);
    pack_path(repo, number, "paw", path);
    status = os_delete(path);
    return status == PB_NOT_FOUND ? PB_OK : status;
}

PB_STATUS pb_clean(PB_REPO *repo, PB_PROGRESS progress, void *context)
{
    char (*names)[40];
    uint32_t count, i, missing = 0, moved = 0;
    uint64_t *used = NULL;
    uint32_t *numbers = NULL, packs;
    PB_STATUS status = pb_flush(repo);

    if (status)
        return status;
    for (i = 0; i < repo->ChunkRoom; i++)
        repo->Chunks[i].Used = 0;

    status = pb_day_list(repo, &names, &count);
    if (status)
        return status;
    for (i = 0; !status && i < count; i++)
    {
        PB_DAY day;
        PB_ENTRY *entry = malloc(sizeof(*entry));
        PB_READER *reader = NULL;

        if (progress && !progress(context, i, count * 2))
            status = PB_CANCELED;
        if (!status)
            status = entry ? pb_day_read(repo, names[i], &day) : PB_NOMEM;
        if (!status)
        {
            uint32_t j;
            mark(repo, (const uint8_t *)day.Ids, day.IdCount, &missing);
            reader = pb_reader_new(repo, &day);
            status = reader ? PB_OK : PB_NOMEM;
            while (!status && !(status = pb_reader_next(reader, entry)))
            {
                mark(repo, entry->Ids, entry->IdCount, &missing);
                for (j = 0; j < entry->StreamCount; j++)
                    mark(repo, entry->Streams[j].Ids, entry->Streams[j].IdCount, &missing);
            }
            if (status == PB_END)
                status = PB_OK;
            pb_reader_free(reader);
            pb_day_free(&day);
        }
        free(entry);
    }
    free(names);
    /* If a day can't be read, nobody knows what it needs. Then nothing goes. */
    if (status)
        return status == PB_NOT_FOUND ? PB_DAMAGED : status;

    packs = repo->PackCount;
    used = calloc(packs + 1, sizeof(*used));
    numbers = malloc((packs + 1) * sizeof(*numbers));
    if (!used || !numbers)
        status = PB_NOMEM;
    else
    {
        for (i = 0; i < packs; i++)
            numbers[i] = repo->Packs[i].Number;
        for (i = 0; i < repo->ChunkRoom; i++)
        {
            PACK *pack;
            if (repo->Chunks[i].Size && repo->Chunks[i].Used && (pack = find_pack(repo, repo->Chunks[i].Pack)))
                used[pack - repo->Packs] += repo->Chunks[i].Stored + PB_TAG_SIZE + PACK_ENTRY;
        }
        /* First move what is still needed out of the packs that are mostly empty */
        for (i = 0; !status && i < packs; i++)
        {
            PACK *pack = find_pack(repo, numbers[i]);
            if (progress && !progress(context, packs + i, packs * 2))
                status = PB_CANCELED;
            else if (used[i] && used[i] < pack->Size / 2)
            {
                status = move_pack(repo, numbers[i], 0);
                moved++;
            }
            else if (used[i])
                numbers[i] = NO_PACK;       /* stays as it is */
        }
        if (!status)
            status = end_pack(repo);
        if (!status)
            status = forget_index(repo);
        for (i = 0; !status && i < packs; i++)
        {
            if (numbers[i] != NO_PACK)
                status = delete_pack(repo, numbers[i]);
        }
        if (!status)
        {
            /* Pieces nobody needs in packs that stay are still good for later days */
            uint32_t *gone = numbers;
            for (i = 0; !status && i < packs; i++)
                if (gone[i] != NO_PACK)
                    break;
            if (i < packs)
            {
                CHUNK *old = repo->Chunks;
                uint32_t room = repo->ChunkRoom;
                repo->Chunks = calloc(room, sizeof(CHUNK));
                if (!repo->Chunks)
                {
                    repo->Chunks = old;
                    status = PB_NOMEM;
                }
                else
                {
                    repo->ChunkCount = 0;
                    for (i = 0; i < room; i++)
                        if (old[i].Size && find_pack(repo, old[i].Pack))
                            *add_chunk(repo, &old[i].Id) = old[i];
                    free(old);
                }
            }
        }
    }
    free(used);
    free(numbers);
    return status ? status : write_index(repo);
}

static PB_STATUS check_pack(PB_REPO *repo, uint32_t number)
{
    char path[MAX_PATH_TEXT];
    PACK *pack = find_pack(repo, number), copy;
    OS_FILE *file;
    PB_KEY key;
    uint8_t *list = NULL, *whole = NULL, *plain = NULL;
    uint32_t count = 0, i;
    uint64_t offset = PACK_HEADER;
    PB_STATUS status;

    copy = *pack;
    if (!need_scratch(repo, ZSTD_compressBound(PB_MAX_CHUNK)))
        return PB_NOMEM;
    pack_path(repo, number, "paw", path);
    status = os_open(path, 1, &file);
    if (status)
        return status;
    status = read_pack_list(repo, &copy, file, &key, &list, &count);
    if (!status && copy.Size != pack->Size)
        status = PB_DAMAGED;
    if (!status)
    {
        whole = malloc((size_t)copy.Size);
        plain = malloc(PB_MAX_CHUNK);
        status = whole && plain ? os_read(file, 0, whole, (size_t)copy.Size) : PB_NOMEM;
    }
    for (i = 0; !status && i < count; i++)
    {
        const uint8_t *entry = list + i * PACK_ENTRY;
        uint32_t stored = get32(entry + 32), size = get32(entry + 36);
        PB_ID id;

        memcpy(id.b, entry, PB_ID_SIZE);
        if (size > PB_MAX_CHUNK || stored > repo->ScratchRoom || offset + stored + PB_TAG_SIZE > copy.Size ||
            !pb_unseal(&key, (uint32_t)offset, NULL, 0, whole + offset, stored, repo->Scratch))
        {
            status = PB_DAMAGED;
            break;
        }
        status = unpress(repo, &id, repo->Scratch, stored, get32(entry + 40), plain, size);
        offset += (uint64_t)stored + PB_TAG_SIZE;
    }
    pb_wipe(&key, sizeof(key));
    free(list);
    free(whole);
    free(plain);
    os_close(file);
    return status;
}

/* A pack that isn't what was written: out of the way, but not deleted. What's in it will be saved again. */
static PB_STATUS set_aside(PB_REPO *repo, uint32_t number)
{
    char from[MAX_PATH_TEXT], to[MAX_PATH_TEXT];
    PB_STATUS status;

    drop_pack(repo, number);
    status = sift_chunks(repo, not_in_pack, number);
    if (status)
        return status;
    status = forget_index(repo);
    if (status)
        return status;
    pack_path(repo, number, "paw", from);
    pack_path(repo, number, "bad", to);
    return os_rename(from, to);
}

PB_STATUS pb_check(PB_REPO *repo, uint32_t part, uint32_t parts, uint32_t *bad, PB_PROGRESS progress, void *context)
{
    uint32_t *numbers, count = 0, i;
    PB_STATUS status = pb_flush(repo);

    *bad = 0;
    if (status)
        return status;
    numbers = malloc((repo->PackCount + 1) * sizeof(*numbers));
    if (!numbers)
        return PB_NOMEM;
    for (i = 0; i < repo->PackCount; i++)
        if (repo->Packs[i].Number % parts == part)
            numbers[count++] = repo->Packs[i].Number;
    for (i = 0; !status && i < count; i++)
    {
        if (progress && !progress(context, i, count))
        {
            status = PB_CANCELED;
            break;
        }
        status = check_pack(repo, numbers[i]);
        if (status == PB_DAMAGED || status == PB_IO)
        {
            /* Is only this one bad, or is the disk gone? */
            if (!pb_exists(repo->Path))
                break;
            (*bad)++;
            status = set_aside(repo, numbers[i]);
        }
    }
    free(numbers);
    return status ? status : write_index(repo);
}

/***** new keys *****/

PB_STATUS pb_rekey(PB_REPO *repo, const char *code, const PB_KEY *fresh, PB_PROGRESS progress, void *context)
{
    PB_KEY old = repo->Key;
    uint8_t oldid[8];
    PB_STATUS status = pb_flush(repo);

    if (status)
        return status;
    if (repo->OldCount == MAX_OLD_KEYS)
    {
        /* begun many times and never finished */
        status = pb_rekey_continue(repo, progress, context);
        if (status)
            return status;
    }
    memcpy(oldid, repo->KeyId, 8);
    memcpy(repo->Old[repo->OldCount].Id, oldid, 8);
    repo->Old[repo->OldCount++].Key = old;
    repo->Key = *fresh;
    key_id(&repo->Key, repo->KeyId);
    status = write_keys(repo, code, NULL);
    if (status && !pb_exists(repo->Path))
        return status;                  /* the disk is gone, what's on it opens with the old or the new key */
    if (status)
    {
        /* Which of the two files got the new key is not known: put the old one back */
        repo->Key = old;
        memcpy(repo->KeyId, oldid, 8);
        repo->OldCount--;
        return status;
    }
    pb_wipe(&old, sizeof(old));
    return pb_rekey_continue(repo, progress, context);
}

PB_STATUS pb_rekey_continue(PB_REPO *repo, PB_PROGRESS progress, void *context)
{
    uint32_t *numbers, count = 0, i, days;
    char (*names)[40];
    uint8_t *keys;
    size_t size;
    PB_STATUS status = pb_flush(repo);

    if (status || !repo->OldCount)
        return status;
    numbers = malloc((repo->PackCount + 1) * sizeof(*numbers));
    if (!numbers)
        return PB_NOMEM;
    for (i = 0; i < repo->PackCount; i++)
        if (memcmp(repo->Packs[i].KeyId, repo->KeyId, 8))
            numbers[count++] = repo->Packs[i].Number;
    if (count)
        status = forget_index(repo);

    for (i = 0; !status && i < count; i++)
    {
        if (progress && !progress(context, i, count))
        {
            status = PB_CANCELED;
            break;
        }
        status = move_pack(repo, numbers[i], 1);
        if (!status)
            status = end_pack(repo);
        if (!status)
            status = delete_pack(repo, numbers[i]);
        else if (status == PB_DAMAGED && pb_exists(repo->Path))
        {
            status = end_pack(repo);    /* what could be saved */
            if (!status)
                status = set_aside(repo, numbers[i]);
            repo->Damaged++;
        }
    }
    free(numbers);
    if (status)
        return status;

    status = pb_day_list(repo, &names, &days);
    for (i = 0; !status && i < days; i++)
    {
        PB_DAY day;
        uint8_t id[8];
        status = read_day(repo, names[i], &day, id);
        if (status == PB_DAMAGED)
        {
            status = PB_OK;             /* it was broken before */
            continue;
        }
        if (!status && memcmp(id, repo->KeyId, 8))
            status = pb_day_write(repo, &day);
        pb_day_free(&day);
    }
    free(names);
    if (!status)
        status = write_index(repo);
    if (status)
        return status;

    /* Nothing needs the old keys now */
    status = load_keys(repo->Path, 1, &keys, &size);
    if (status)
        return status;
    i = repo->OldCount;
    repo->OldCount = 0;
    status = write_keys(repo, NULL, keys);
    if (status)
        repo->OldCount = i;
    else
        pb_wipe(repo->Old, sizeof(repo->Old));
    free(keys);
    return status;
}

/***** where to cut *****/

#define CUT_LEAST   (256u << 10)
#define CUT_AIM     (1u << 20)

/* FastCDC: a sum over the last 64 bytes decides. Something put into the middle of a file moves the cuts along with it. */
uint32_t pb_cut(const uint8_t *data, uint32_t size)
{
    static uint64_t gear[256];
    static int ready;
    uint64_t sum = 0, seed;
    uint32_t i, normal;

    if (!ready)
    {
        /* splitmix64 from 0. These numbers are part of what makes days share pieces: never change them. */
        for (seed = 0, i = 0; i < 256; i++)
        {
            uint64_t z = (seed += 0x9e3779b97f4a7c15ull);
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            gear[i] = z ^ (z >> 31);
        }
        ready = 1;
    }
    if (size <= CUT_LEAST)
        return size;
    if (size > PB_MAX_CHUNK)
        size = PB_MAX_CHUNK;
    normal = size < CUT_AIM ? size : CUT_AIM;
    for (i = CUT_LEAST; i < normal; i++)
    {
        sum = (sum << 1) + gear[data[i]];
        if (!(sum >> 42))               /* 22 bits: seldom, before the size we aim at */
            return i + 1;
    }
    for (; i < size; i++)
    {
        sum = (sum << 1) + gear[data[i]];
        if (!(sum >> 46))               /* 18 bits: soon */
            return i + 1;
    }
    return size;
}
