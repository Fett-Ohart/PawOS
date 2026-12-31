/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What an update is made of. Everything here came from the internet, so nothing is trusted before it is checked
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing in this folder knows Windows, so tests/run.sh runs on any computer. FORMAT.md describes the files.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PU_MAX_NOTE     (256u << 10)        /* update.txt */
#define PU_MAX_LIST     (32u << 20)         /* the list of files, unpacked */
#define PU_MAX_FILE     (1u << 30)          /* one file */
#define PU_MAX_PARTS    16
#define PU_MAX_FILES    64                  /* in a set of lists */
#define PU_NAME         80
#define PU_HASH         32
#define PU_KNOWN        8                   /* so many bytes of a hash tell earlier versions of a file apart */

typedef enum
{
    PU_OK = 0,
    PU_NOT_OURS,        /* the signature is missing or wrong */
    PU_BROKEN,          /* signed, but this PawOS can't read it */
    PU_NOMEM,
    PU_DAMAGED          /* a file isn't what the signed text says */
} PU_STATUS;

typedef struct { uint8_t b[PU_HASH]; } PU_SHA;

/***** the signed text *****/

/* Public keys: x and y of a point on the curve P-256. "keys" ends with an entry of zeros. */
typedef struct { uint8_t xy[64]; } PU_KEY;

/* Cuts the signature off. The text stays in "data" and gets a zero at its end, so there has to be room for one more byte. */
PU_STATUS pu_open(char *data, size_t size, const PU_KEY *keys, char **text);

typedef enum { PU_ASK_ON, PU_ASK_OFF, PU_ALWAYS } PU_ASK;

typedef struct
{
    char Id[24];
    PU_ASK Ask;
    char Icon[16];      /* chip, shield, brush, ... The window has a picture for each it knows */
    char Title[PU_NAME], About[200];
} PU_PART;

typedef struct { char Name[PU_NAME]; uint64_t Size; PU_SHA Sha; } PU_FILE;

typedef struct
{
    char Version[24];
    uint32_t Number;            /* only for lists, counts up */
    int Year, Month, Day;       /* 0 if not said */
    char Where[40];             /* the release that the files are in */
    PU_FILE List, Pack;         /* the pack has no hash of its own: each file in it has one */
    uint32_t PartCount;
    PU_PART Parts[PU_MAX_PARTS];
    uint32_t FileCount;         /* only for lists */
    PU_FILE Files[PU_MAX_FILES];
    char *News;                 /* in "text" */
} PU_NOTE;

/* kind: "system" or "lists". The text is taken apart in place. */
PU_STATUS pu_read_note(char *text, const char *kind, PU_NOTE *note);

int pu_version(const char *text, unsigned parts[4]);
int pu_newer(const char *version, const char *than);        /* 0.10 is newer than 0.9 */

/***** the list of files *****/

enum { PU_PUT = 'F', PU_DROP = 'D', PU_VALUE = 'V', PU_NOVALUE = 'X' };

typedef struct
{
    char What;
    uint8_t Part;               /* index into Parts */
    PU_SHA Sha;
    uint64_t Size, Offset, Packed;
    const char *Known;          /* hashes of this file in earlier versions, 16 hex digits each, one after the other */
    const char *Path;           /* a file: W\system32\x.dll in the folder of Windows, S\... on the drive. A value: its key */
    const char *Name;           /* a value: its name, "" for the default one */
    uint32_t Type;
    const char *New, *Old;      /* in hex. Old: the values it had in earlier versions, see pu_was */
} PU_ENTRY;

typedef struct { PU_ENTRY *Entries; uint32_t Count; char *Text; } PU_LIST;

/* "text" (from malloc, with a zero at its end) belongs to the list afterwards */
PU_STATUS pu_read_list(char *text, const PU_NOTE *note, PU_LIST *list);
void pu_free_list(PU_LIST *list);
int pu_good_path(const char *path);
int pu_good_name(const char *name);     /* of a file to download */
int pu_known(const PU_ENTRY *entry, const PU_SHA *sha);
int pu_was(const PU_ENTRY *entry, const char *now);         /* now: in hex, or "-" if it isn't there */
int pu_is_program(const char *path);    /* nobody edits those by hand */
/* returns the number of bytes, or -1 */
int pu_unhex(const char *hex, uint8_t *out, size_t room);

/***** hashes and unpacking *****/

typedef struct PU_HASHER PU_HASHER;
PU_HASHER *pu_hash_begin(void);
void pu_hash_add(PU_HASHER *hasher, const void *data, size_t size);
void pu_hash_end(PU_HASHER *hasher, PU_SHA *sha);           /* frees it. sha may be NULL */
void pu_hash(const void *data, size_t size, PU_SHA *sha);

/* Takes a file out of a pack piece by piece. "write" returns 0 to stop. */
typedef int (*PU_WRITE)(void *context, const void *data, size_t size);
typedef struct PU_UNPACK PU_UNPACK;
PU_UNPACK *pu_unpack_begin(uint64_t size, PU_WRITE write, void *context);
PU_STATUS pu_unpack_add(PU_UNPACK *unpack, const void *data, size_t size);
PU_STATUS pu_unpack_end(PU_UNPACK *unpack, PU_SHA *sha);    /* frees it; PU_DAMAGED if the file isn't whole */

#ifdef __cplusplus
}
#endif
