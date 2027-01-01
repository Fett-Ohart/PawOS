/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A small SMB 3 server: always encrypted, always with a password
 *
 * Knows nothing about Windows or sockets, so it can be tested anywhere.
 * One call of ps_serve() handles one connection from start to end.
 */
#ifndef _PAWSHARE_SERVER_H_
#define _PAWSHARE_SERVER_H_

#include <stddef.h>
#include <stdint.h>

typedef uint32_t nts;

#define PS_OK                   0x00000000u
#define PS_PENDING              0x00000103u
#define PS_BUFFER_OVERFLOW      0x80000005u
#define PS_NO_MORE_FILES        0x80000006u
#define PS_NOT_IMPLEMENTED      0xC0000002u
#define PS_INVALID_CLASS        0xC0000003u
#define PS_LENGTH_MISMATCH      0xC0000004u
#define PS_INVALID_PARAMETER    0xC000000Du
#define PS_NO_SUCH_FILE         0xC000000Fu
#define PS_INVALID_REQUEST      0xC0000010u
#define PS_END_OF_FILE          0xC0000011u
#define PS_MORE_PROCESSING      0xC0000016u
#define PS_ACCESS_DENIED        0xC0000022u
#define PS_BUFFER_TOO_SMALL     0xC0000023u
#define PS_NAME_INVALID         0xC0000033u
#define PS_NAME_NOT_FOUND       0xC0000034u
#define PS_NAME_COLLISION       0xC0000035u
#define PS_PATH_NOT_FOUND       0xC000003Au
#define PS_SHARING_VIOLATION    0xC0000043u
#define PS_NO_EAS               0xC0000052u
#define PS_LOCK_CONFLICT        0xC0000054u
#define PS_LOCK_NOT_GRANTED     0xC0000055u
#define PS_NOT_LOCKED           0xC000007Eu
#define PS_LOGON_FAILURE        0xC000006Du
#define PS_DISK_FULL            0xC000007Fu
#define PS_NO_RESOURCES         0xC000009Au
#define PS_NOT_SUPPORTED        0xC00000BBu
#define PS_IS_DIRECTORY         0xC00000BAu
#define PS_NETWORK_NAME_GONE    0xC00000C9u
#define PS_BAD_NETWORK_NAME     0xC00000CCu
#define PS_REQUEST_REFUSED      0xC00000D0u
#define PS_UNEXPECTED_IO        0xC00000E9u
#define PS_NOT_EMPTY            0xC0000101u
#define PS_NOT_A_DIRECTORY      0xC0000103u
#define PS_FILE_CLOSED          0xC0000128u
#define PS_NO_SUCH_SESSION      0xC0000203u

#define PS_NAME_MAX     1024    /* characters of a path inside a share */
#define PS_SHARES_MAX   32

/* Times count 100 ns since 1601, as in Windows. Attributes are Windows' too. */
typedef struct ps_info {
    uint64_t created, accessed, written, changed;
    uint64_t size, allocated, id;
    uint32_t attributes, links;
    int delete_pending;
} ps_info;

typedef struct ps_entry {
    ps_info info;
    uint16_t name[256];
    unsigned length;            /* characters */
} ps_entry;

typedef struct ps_share {
    uint16_t name[81], remark[81];      /* end with 0 */
    int read_only;
    void *data;                         /* whatever the file side needs */
} ps_share;

/* What the rest of the world does for the server. All names are UTF-16 and
 * checked already: no "..", no empty parts, no streams, no leading backslash;
 * the empty name is the shared folder itself. The file side must not follow
 * links out of the shared folder. */
typedef struct ps_host {
    /* Whole blocks only: 0 is good, anything else ends the connection */
    int (*receive)(void *me, void *to, size_t size);
    int (*send)(void *me, const void *from, size_t size);
    void (*random)(void *me, void *to, size_t size);
    uint64_t (*now)(void *me);

    /* 0 if there is such a person. The hash is MD4 of the password. */
    int (*password)(void *me, const uint16_t *user, unsigned length,
                    uint8_t hash[16]);
    /* Called for every try. Waits if somebody keeps guessing. */
    void (*signed_in)(void *me, int good);

    /* Share number n, or 0. A copy, as somebody may change the list. */
    int (*share)(void *me, unsigned n, ps_share *share);

    nts (*open)(void *me, void *share, const uint16_t *name, unsigned length,
                uint32_t access, uint32_t attributes, uint32_t sharing,
                uint32_t disposition, uint32_t options, void **file,
                uint32_t *action);
    void (*close)(void *me, void *file);
    nts (*info)(void *me, void *file, ps_info *info);
    nts (*read)(void *me, void *file, uint64_t at, void *to, uint32_t *size);
    nts (*write)(void *me, void *file, uint64_t at, const void *from,
                 uint32_t *size);
    nts (*flush)(void *me, void *file);
    nts (*set_size)(void *me, void *file, uint64_t size);
    /* Zeros mean "leave as it is" */
    nts (*set_basic)(void *me, void *file, const ps_info *info);
    nts (*set_delete)(void *me, void *file, int yes);
    nts (*rename)(void *me, void *file, void *share, const uint16_t *name,
                  unsigned length, int replace);
    nts (*lock)(void *me, void *file, uint64_t at, uint64_t size,
                int exclusive, int unlock);
    /* PS_NO_MORE_FILES at the end */
    nts (*list)(void *me, void *file, int restart, ps_entry *entry);
    nts (*space)(void *me, void *share, uint64_t *total, uint64_t *free);
} ps_host;

typedef struct ps_config {
    const ps_host *host;
    uint8_t guid[16];
    uint16_t computer[16];      /* the PC's name, ends with 0 */
} ps_config;

void ps_serve(const ps_config *config, void *me);

#ifdef PS_FUZZ
/* Somebody who is signed in already and talks without encryption */
void ps_serve_inside(const ps_config *config, void *me);
extern void (*ps_heard)(const uint8_t *p, size_t size);
#endif

#endif
