/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files on other computers, over SMB 2 and 3
 *
 * Plain C without Windows headers, so tests/smbfs_test.c can run it on Linux
 * against Samba. Text is UTF-8, paths use backslashes and have none in front.
 * Statuses are the server's own NTSTATUS values, passed on as they came.
 */
#ifndef SMBFS_H
#define SMBFS_H

#include <stddef.h>
#include <stdint.h>

typedef uint32_t nts;

#define NTS_OK                  0x00000000u
#define NTS_BUFFER_OVERFLOW     0x80000005u
#define NTS_NO_MORE_FILES       0x80000006u
#define NTS_INVALID_HANDLE      0xC0000008u
#define NTS_INVALID_PARAMETER   0xC000000Du
#define NTS_END_OF_FILE         0xC0000011u
#define NTS_NO_MEMORY           0xC0000017u
#define NTS_ACCESS_DENIED       0xC0000022u
#define NTS_LOGON_FAILURE       0xC000006Du
#define NTS_BAD_NETWORK_PATH    0xC00000BEu
#define NTS_NETWORK_NAME_DELETED 0xC00000C9u
#define NTS_BAD_NETWORK_NAME    0xC00000CCu
#define NTS_USER_SESSION_DELETED 0xC0000203u
#define NTS_DISCONNECTED        0xC000020Cu
#define NTS_NOT_SUPPORTED       0xC00000BBu
#define NTS_SESSION_EXPIRED     0xC000035Cu

/* Who to be on a server. Empty user: come as a guest. */
typedef struct {
    char domain[128];
    char user[128];
    char password[256];
} smbfs_login;

typedef struct {
    uint32_t access, attributes, share, disposition, options;
} smbfs_open_in;

/* Same order as in the driver's reply */
typedef struct {
    uint64_t handle;
    uint32_t action, attributes;
    uint64_t created, accessed, written, changed;
    uint64_t allocation, size;
} smbfs_open_out;

typedef struct {
    int dialect;                /* 0x0202 ... 0x0311 */
    int is_signed, is_encrypted, is_guest;
} smbfs_state;

/* What the program around it has to bring along */
typedef struct {
    /* Fills in how `owner` signs in to `server`; leaves it empty for a guest */
    void (*get_login)(uint64_t owner, const char *server, smbfs_login *login);
    /* Turns a computer's name into an address libsmb2 can connect to.
     * 0 = nobody by that name. */
    int (*find_server)(const char *server, char *address, size_t size);
} smbfs_host;

void smbfs_init(const smbfs_host *host);
void smbfs_stop(void);          /* give up everything that waits, for shutdown */
void smbfs_exit(void);

/* Is there such a server and share, and may this person in? */
nts smbfs_check(uint64_t owner, const char *server, const char *share,
                smbfs_state *state);
/* A one-time connection with exactly this name and password, kept nowhere */
nts smbfs_try_login(const char *server, const char *share,
                    const smbfs_login *login, smbfs_state *state);
/* The password for a server changed, or somebody signed off: drop the
 * connections. server NULL = all of them, share NULL = all shares. */
void smbfs_forget(uint64_t owner, const char *server, const char *share);
/* Files open on that share */
int smbfs_open_files(uint64_t owner, const char *server, const char *share);

nts smbfs_open(uint64_t owner, const char *server, const char *share,
               const char *path, const smbfs_open_in *in, smbfs_open_out *out);
nts smbfs_close(uint64_t handle);
nts smbfs_read(uint64_t handle, uint64_t offset, void *buffer, uint32_t length,
               uint32_t *done);
nts smbfs_write(uint64_t handle, uint64_t offset, const void *buffer,
                uint32_t length, uint32_t *done);
nts smbfs_flush(uint64_t handle);
/* flags: SMB2's own, 1 = start over, 2 = only one entry */
nts smbfs_list(uint64_t handle, uint8_t info_class, uint8_t flags,
               const char *pattern, void *buffer, uint32_t length,
               uint32_t *done);
/* type: 1 = file, 2 = file system, 3 = security. The bytes are what Windows
 * itself uses for that class. */
nts smbfs_query(uint64_t handle, uint8_t type, uint8_t info_class,
                uint32_t extra, void *buffer, uint32_t length, uint32_t *done);
nts smbfs_set(uint64_t handle, uint8_t type, uint8_t info_class,
              uint32_t extra, const void *buffer, uint32_t length);
nts smbfs_rename(uint64_t handle, const char *new_path, int replace);
/* flags: 1 = shared, 2 = exclusive, 4 = unlock. Never waits. */
nts smbfs_lock(uint64_t handle, uint64_t offset, uint64_t length,
               uint32_t flags);

/* Calls found() for every shared folder of a server */
typedef void (*smbfs_share_cb)(void *arg, const char *name, const char *remark);
nts smbfs_shares(uint64_t owner, const char *server, smbfs_share_cb found,
                 void *arg);

#endif
