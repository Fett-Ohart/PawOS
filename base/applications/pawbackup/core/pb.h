/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The backup itself: what lies on the backup disk, and how to put things in and get them out
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing in this folder knows Windows, so the tests run on any computer. FORMAT.md describes the files.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    PB_OK = 0,
    PB_IO,          /* the disk said no */
    PB_FULL,        /* no room left */
    PB_DAMAGED,     /* something isn't what was written */
    PB_WRONG_KEY,   /* locked, and this isn't the code */
    PB_NOMEM,
    PB_CANCELED,
    PB_NOT_FOUND,
    PB_BUSY,        /* somebody else is using this backup */
    PB_NEWER,       /* made by a newer PawOS */
    PB_END          /* only from pb_reader_next: that was the last one. Never the same as "not found". */
} PB_STATUS;

#define PB_ID_SIZE      32          /* SHA-256 of the content */
#define PB_KEY_SIZE     32
#define PB_MAX_CHUNK    (4u << 20)
#define PB_CODE_LENGTH  25          /* letters and digits, without the dashes */
#define PB_CODE_TEXT    (PB_CODE_LENGTH + 4 + 1)

typedef struct { uint8_t b[PB_ID_SIZE]; } PB_ID;

typedef struct PB_REPO PB_REPO;

/* Says how far it is. Return 0 to stop. */
typedef int (*PB_PROGRESS)(void *context, uint64_t done, uint64_t total);

/***** Files (os_win.c, tests/os_posix.c). Paths are UTF-8. *****/

typedef struct OS_FILE OS_FILE;
typedef void (*OS_LIST)(void *context, const char *name, uint64_t size, int isdir);

PB_STATUS os_create(const char *path, OS_FILE **file);
PB_STATUS os_open(const char *path, int fromdisk, OS_FILE **file);  /* fromdisk: not from the memory of the system */
PB_STATUS os_lock(const char *path, OS_FILE **file);                /* PB_BUSY if another one has it */
PB_STATUS os_write(OS_FILE *file, const void *data, size_t size);
PB_STATUS os_read(OS_FILE *file, uint64_t offset, void *data, size_t size);
uint64_t  os_size(OS_FILE *file);
PB_STATUS os_flush(OS_FILE *file);
void      os_close(OS_FILE *file);
PB_STATUS os_rename(const char *from, const char *to);              /* replaces */
PB_STATUS os_delete(const char *path);
PB_STATUS os_mkdir(const char *path);                               /* fine if it is there */
PB_STATUS os_list(const char *path, OS_LIST callback, void *context);
int       os_random(void *data, size_t size);                       /* 0 if there is no good randomness */

/***** Secrets (crypt.c) *****/

typedef struct { uint8_t b[PB_KEY_SIZE]; } PB_KEY;

void pb_sha256(const void *data, size_t size, uint8_t out[32]);
void pb_hmac(const uint8_t *key, size_t keysize, const void *a, size_t asize, const void *b, size_t bsize, uint8_t out[32]);
/* AES-256-GCM. The tag goes behind the data. A key and a number are never used twice. */
int  pb_seal(const PB_KEY *key, uint32_t number, const void *aad, size_t aadsize, const uint8_t *in, size_t size, uint8_t *out);
int  pb_unseal(const PB_KEY *key, uint32_t number, const void *aad, size_t aadsize, const uint8_t *in, size_t size, uint8_t *out);
void pb_wipe(void *data, size_t size);
#define PB_TAG_SIZE 16

int  pb_code_make(char code[PB_CODE_TEXT]);                 /* ABCDE-FGHJK-... */
int  pb_code_read(const char *typed, char code[PB_CODE_TEXT]);  /* tidies up what was typed, 0 if it has a typo */

/***** The backup *****/

/* code is NULL for a backup without a lock */
PB_STATUS pb_create(const char *path, const char *code, PB_REPO **repo);
/* Either the code or the key that this PC remembers, or neither for a backup without a lock */
PB_STATUS pb_open(const char *path, const char *code, const PB_KEY *key, PB_REPO **repo);
void      pb_close(PB_REPO *repo);
int       pb_exists(const char *path);
PB_STATUS pb_read_id(const char *path, uint8_t id[16]);
PB_STATUS pb_is_locked(const char *path, int *locked);

const PB_KEY *pb_key(PB_REPO *repo);
const uint8_t *pb_repo_id(PB_REPO *repo);                   /* 16 bytes, stays the same for good */
uint32_t  pb_damaged_packs(PB_REPO *repo);                  /* packs that could not be read when it was opened */
int       pb_rekey_pending(PB_REPO *repo);                  /* new keys were begun and not finished */

PB_STATUS pb_put(PB_REPO *repo, const void *data, uint32_t size, PB_ID *id);
int       pb_has(PB_REPO *repo, const PB_ID *id);
PB_STATUS pb_get(PB_REPO *repo, const PB_ID *id, void *data, uint32_t room, uint32_t *size);
/* Everything put so far is on the disk, read back and compared */
PB_STATUS pb_flush(PB_REPO *repo);
uint64_t  pb_written(PB_REPO *repo);                        /* bytes on the backup disk since it was opened */

/* How long the next piece of a file is. The same content is cut in the same places, wherever it lies. */
uint32_t  pb_cut(const uint8_t *data, uint32_t size);

typedef struct
{
    char      Name[40];         /* 20261231-151200-ab12, also the name of the file */
    uint64_t  Time;             /* 100 ns since 1601, UTC */
    char      Title[200];
    char      Computer[64];
    uint32_t  Files, Folders, Skipped;
    uint32_t  Photos, Documents, Programs;
    uint64_t  Bytes, Added;
    uint32_t  IdCount;          /* the list of files, in pieces */
    PB_ID    *Ids;
} PB_DAY;

PB_STATUS pb_day_write(PB_REPO *repo, const PB_DAY *day);
PB_STATUS pb_day_read(PB_REPO *repo, const char *name, PB_DAY *day);    /* pb_day_free afterwards */
void      pb_day_free(PB_DAY *day);
PB_STATUS pb_day_delete(PB_REPO *repo, const char *name);
/* The names, oldest first. Free with free(). */
PB_STATUS pb_day_list(PB_REPO *repo, char (**names)[40], uint32_t *count);

/* Throws out what no day needs any more */
PB_STATUS pb_clean(PB_REPO *repo, PB_PROGRESS progress, void *context);
/* Reads packs from the disk and checks every byte. part of parts: 0 of 1 is all of them.
 * Bad packs are set aside, so the next backup saves their content again. */
PB_STATUS pb_check(PB_REPO *repo, uint32_t part, uint32_t parts, uint32_t *bad, PB_PROGRESS progress, void *context);
/* Everything gets a new key. Can be stopped at any moment and goes on later.
 * The caller makes the key and the code and keeps them safe BEFORE this: from the first moment on nothing else opens it. */
PB_STATUS pb_rekey(PB_REPO *repo, const char *code, const PB_KEY *fresh, PB_PROGRESS progress, void *context);
PB_STATUS pb_rekey_continue(PB_REPO *repo, PB_PROGRESS progress, void *context);

/***** The list of files in a day (list.c) *****/

typedef enum { PB_FOLDER = 1, PB_FILE = 2, PB_HARDLINK = 3, PB_REPARSE_FILE = 4, PB_REPARSE_FOLDER = 5 } PB_TYPE;

typedef struct
{
    const uint8_t *Name;        /* UTF-16, not aligned, like ":notes:$DATA" */
    uint32_t NameChars;
    uint64_t Size;
    uint32_t IdCount;
    const uint8_t *Ids;
} PB_STREAM;

#define PB_MAX_STREAMS 64

typedef struct
{
    PB_TYPE  Type;
    uint32_t Attributes;
    uint64_t Created, Written, Changed;
    uint64_t Size;
    uint64_t FileId;
    const uint8_t *Path;        /* UTF-16 from the top of the drive, without a backslash in front, not aligned */
    uint32_t PathChars;
    const uint8_t *Security;    /* self-relative descriptor */
    uint32_t SecuritySize;
    const uint8_t *Extra;       /* reparse data, or the path that a hard link shares its content with */
    uint32_t ExtraSize;
    uint32_t IdCount;
    const uint8_t *Ids;
    uint32_t StreamCount;
    PB_STREAM Streams[PB_MAX_STREAMS];
} PB_ENTRY;

typedef struct PB_WRITER PB_WRITER;
typedef struct PB_READER PB_READER;

PB_WRITER *pb_writer_new(PB_REPO *repo);
PB_STATUS  pb_writer_add(PB_WRITER *writer, const PB_ENTRY *entry);
PB_STATUS  pb_writer_end(PB_WRITER *writer, PB_DAY *day);   /* gives day the pieces, frees the writer */
void       pb_writer_free(PB_WRITER *writer);

PB_READER *pb_reader_new(PB_REPO *repo, const PB_DAY *day); /* day has to stay */
/* PB_END at the end. What entry points to is good until the next call. */
PB_STATUS  pb_reader_next(PB_READER *reader, PB_ENTRY *entry);
void       pb_reader_free(PB_READER *reader);

/* The order of the list: a folder, then everything in it, then its neighbor */
int        pb_path_compare(const uint8_t *a, uint32_t achars, const uint8_t *b, uint32_t bchars);

#ifdef __cplusplus
}
#endif
