/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files on other computers, over SMB 2 and 3
 *
 * libsmb2 also has functions that look like open() and read(). They lose what
 * Windows programs need (who else may open the file, the real error, hidden
 * files, times), so this uses its raw requests: what a program asked for goes
 * to the server as it is, and the answer comes back as it is.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include "rx-wsapoll.h"
#define poll            WSAPoll
typedef CRITICAL_SECTION mutex;
#define mutex_init(m)   InitializeCriticalSection(m)
#define mutex_free(m)   DeleteCriticalSection(m)
#define lock(m)         EnterCriticalSection(m)
#define unlock(m)       LeaveCriticalSection(m)
#define now_ms()        ((uint64_t)GetTickCount64())
#define strcasecmp      _stricmp
#else
#include <poll.h>
#include <pthread.h>
#include <strings.h>
#include <time.h>
typedef pthread_mutex_t mutex;
#define mutex_init(m)   pthread_mutex_init(m, NULL)
#define mutex_free(m)   pthread_mutex_destroy(m)
#define lock(m)         pthread_mutex_lock(m)
#define unlock(m)       pthread_mutex_unlock(m)
static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <smb2/smb2.h>
#include <smb2/libsmb2.h>
#include <smb2/libsmb2-raw.h>
#include <smb2/libsmb2-dcerpc-srvsvc.h>

#include "smbfs.h"

#define CONNECT_MS      10000   /* a server at home answers faster than that */
#define ANSWER_MS       30000   /* a sleeping disk may need a while to start */
#define ECHO_MS         4000
#define IDLE_MS         45000   /* silent for so long: ask if it's still there */
#define DROP_MS         300000  /* nobody uses it any more: hang up */
#define QUICK_MS        1000
#define SULK_MS         5000    /* don't knock again right after "nobody home" */
#define AHEAD           (256 * 1024)
#define AHEAD_MS        2000
#define MAX_PIECE       (1024 * 1024)

typedef struct conn conn;

typedef struct smbfile {
    struct smbfile *next;
    uint64_t handle;
    int busy, closing;
    conn *c;
    uint32_t generation;        /* of the connection the id belongs to */
    smb2_file_id id;
    smbfs_open_in in;
    int is_dir, may_reopen;
    uint64_t written, size;     /* when it was opened */
    char *path;
    /* A little read ahead, for programs that nibble */
    uint8_t *ahead;
    uint64_t ahead_at, ahead_time, next_read;
    uint32_t ahead_len, ahead_epoch;
} smbfile;

struct conn {
    conn *next;
    int refs;                   /* files and calls that use it */
    int forgotten;
    uint64_t owner;
    char *server, *share;
    mutex lock;                 /* one request at a time */
    struct smb2_context *smb2;
    uint32_t generation;
    uint32_t epoch;             /* counts our writes, ends read-ahead */
    uint64_t last_used, failed_at;
    unsigned sulk;      /* how long not to knock again after a failure */
    nts failed;
};

static smbfs_host host;
static mutex table_lock;        /* conns, files; never held while waiting */
static conn *conns;
static smbfile *files;
static uint64_t next_handle = 1;
static volatile int stopping;

/* ---- one request and its answer ---- */

typedef struct {
    int done;
    nts status;
    void *out;                  /* where the answer goes */
    uint32_t room, got;
    struct smb2_context *smb2;
} op;

static void hang_up(conn *c)
{
    if (c->smb2) {
        struct smb2_context *smb2 = c->smb2;
        c->smb2 = NULL;
        c->generation++;
        smb2_destroy_context(smb2);     /* answers everything that waits */
    }
}

/* Runs the connection until the answer is there. 0 = the connection broke. */
static int pump(struct smb2_context *smb2, op *o, uint32_t patience)
{
    uint64_t end = now_ms() + patience;

    while (!o->done) {
        struct pollfd p[8];
        size_t n, i;
        int wait, timeout = -1;
        const t_socket *fds = smb2_get_fds(smb2, &n, &timeout);
        uint64_t now = now_ms();

        if (stopping || now >= end || n == 0)
            return 0;
        if (n > 8)
            n = 8;
        for (i = 0; i < n; i++) {
            p[i].fd = fds[i];
            p[i].events = (short)smb2_which_events(smb2);
            p[i].revents = 0;
        }
        wait = (int)(end - now);
        if (wait > 500)
            wait = 500;         /* look at `stopping` now and then */
        if (timeout >= 0 && timeout < wait)
            wait = timeout;
        if (poll(p, (unsigned long)n, wait) < 0)
            return 0;
        now = 0;
        for (i = 0; i < n && !o->done; i++) {
            if (p[i].revents) {
                now = 1;
                if (smb2_service_fd(smb2, p[i].fd, p[i].revents) < 0)
                    return o->done;
                break;          /* the list of sockets may have changed */
            }
        }
        if (!now && timeout >= 0 &&
            smb2_service_fd(smb2, (t_socket)-1, 0) < 0)
            return o->done;
    }
    return 1;
}

static int is_gone(nts s)
{
    return s == NTS_USER_SESSION_DELETED || s == NTS_SESSION_EXPIRED ||
           s == NTS_NETWORK_NAME_DELETED;
}

/* Sends one request and waits for it. The caller holds the connection. */
static nts run(conn *c, struct smb2_pdu *pdu, op *o)
{
    if (!pdu)
        return NTS_NO_MEMORY;
    smb2_queue_pdu(c->smb2, pdu);
    if (!pump(c->smb2, o, ANSWER_MS)) {
        hang_up(c);
        return NTS_DISCONNECTED;
    }
    c->last_used = now_ms();
    if (is_gone(o->status)) {
        hang_up(c);
        return NTS_DISCONNECTED;
    }
    return o->status;
}

static void plain_cb(struct smb2_context *smb2, int status, void *data,
                     void *arg)
{
    op *o = arg;

    (void)smb2;
    (void)data;
    if ((nts)status == SMB2_STATUS_PENDING)
        return;
    o->status = (nts)status;
    o->done = 1;
}

static void connect_cb(struct smb2_context *smb2, int status, void *data,
                       void *arg)
{
    op *o = arg;

    (void)data;
    o->status = NTS_OK;
    if (status) {
        o->status = (nts)smb2_get_nterror(smb2);
#ifdef SMBFS_DEBUG
        fprintf(stderr, "connect: %08x %s\n", o->status, smb2_get_error(smb2));
#endif
        if (o->status == 0)
            o->status = NTS_BAD_NETWORK_PATH;
    }
    o->done = 1;
}

static void check_cb(struct smb2_context *smb2, int status, void *data,
                     void *arg)
{
    op *o = arg;

    (void)smb2;
    (void)data;
    o->status = status ? NTS_ACCESS_DENIED : NTS_OK;
    o->done = 1;
}

/* ---- connecting ---- */

static nts dial(const char *server, const char *share,
                const smbfs_login *login, struct smb2_context **result)
{
    struct smb2_context *smb2;
    char address[256];
    op o = { 0 };

    *result = NULL;
    if (host.find_server) {
        if (!host.find_server(server, address, sizeof(address)))
            return NTS_BAD_NETWORK_PATH;
    } else {
        snprintf(address, sizeof(address), "%s", server);
    }

    smb2 = smb2_init_context();
    if (!smb2)
        return NTS_NO_MEMORY;
    smb2_set_security_mode(smb2, SMB2_NEGOTIATE_SIGNING_ENABLED);
    smb2_set_authentication(smb2, SMB2_SEC_NTLMSSP);
    if (login->user[0]) {
        smb2_set_user(smb2, login->user);
        smb2_set_password(smb2, login->password);
        if (login->domain[0])
            smb2_set_domain(smb2, login->domain);
        /* Encrypted if the server can, else signed, never neither */
        smb2_set_sign(smb2, 1);
        smb2_set_seal_if_possible(smb2, 1);
    } else {
        smb2_set_user(smb2, "Guest");
        smb2_set_password(smb2, "");
    }

    if (smb2_connect_share_async(smb2, address, share, NULL, connect_cb,
                                 &o) < 0 || !pump(smb2, &o, CONNECT_MS)) {
        o.done = 1;
        o.status = NTS_BAD_NETWORK_PATH;
    }
    if (o.status) {
        nts s = o.status;
        smb2_destroy_context(smb2);
        return s;
    }
    if (login->user[0] && smb2_get_dialect(smb2) < SMB2_VERSION_0311) {
        memset(&o, 0, sizeof(o));
        if (smb2_check_negotiation_async(smb2, check_cb, &o) ||
            !pump(smb2, &o, CONNECT_MS) || o.status) {
            o.done = 1;
            smb2_destroy_context(smb2);
            return NTS_ACCESS_DENIED;
        }
    }
    smb2_set_passthrough(smb2, 1);
    *result = smb2;
    return NTS_OK;
}

/* Makes sure the connection is up. The caller holds it. */
static nts wake(conn *c)
{
    uint64_t now = now_ms();
    smbfs_login login;
    nts s;

    if (stopping)
        return NTS_DISCONNECTED;
    if (c->smb2 && now - c->last_used > IDLE_MS) {
        /* The PC may have slept, or the server restarted. Find out quickly
         * instead of letting a program wait half a minute. */
        op o = { 0 };
        struct smb2_pdu *pdu = smb2_cmd_echo_async(c->smb2, plain_cb, &o);
        if (!pdu)
            return NTS_NO_MEMORY;
        smb2_queue_pdu(c->smb2, pdu);
        if (!pump(c->smb2, &o, ECHO_MS) || o.status)
            hang_up(c);
        else
            c->last_used = now_ms();
    }
    if (c->smb2)
        return NTS_OK;
    if (c->failed && now - c->failed_at < c->sulk)
        return c->failed;

    memset(&login, 0, sizeof(login));
    if (host.get_login)
        host.get_login(c->owner, c->server, &login);
    s = dial(c->server, c->share, &login, &c->smb2);
    memset(&login, 0, sizeof(login));
    c->failed = s;
    c->failed_at = c->last_used = now_ms();
    /* A quick "nobody home" is a server that is starting. Slow ones would keep
     * programs waiting, and wrong passwords can lock an account. */
    c->sulk = s == NTS_BAD_NETWORK_PATH && c->failed_at - now < QUICK_MS ? QUICK_MS : SULK_MS;
    return s;
}

static void conn_free(conn *c)
{
    hang_up(c);
    mutex_free(&c->lock);
    free(c->server);
    free(c->share);
    free(c);
}

/* Hangs up connections nobody needs any more */
static void sweep(void)
{
    conn *c, **p, *old = NULL;
    uint64_t now = now_ms();

    lock(&table_lock);
    for (p = &conns; (c = *p) != NULL; ) {
        if (!c->refs && (c->forgotten || (now - c->last_used > DROP_MS &&
                                          now - c->failed_at > DROP_MS))) {
            *p = c->next;
            c->next = old;
            old = c;
        } else {
            p = &c->next;
        }
    }
    unlock(&table_lock);
    while (old) {
        c = old;
        old = c->next;
        conn_free(c);
    }
}

static conn *conn_get(uint64_t owner, const char *server, const char *share)
{
    conn *c;
    uint64_t now = now_ms();

    sweep();
    lock(&table_lock);
    for (c = conns; c; c = c->next) {
        if (!c->forgotten && c->owner == owner &&
            !strcasecmp(c->server, server) && !strcasecmp(c->share, share))
            break;
    }
    if (!c && (c = calloc(1, sizeof(*c))) != NULL) {
        c->owner = owner;
        c->server = strdup(server);
        c->share = strdup(share);
        c->last_used = now;
        if (!c->server || !c->share) {
            free(c->server);
            free(c->share);
            free(c);
            c = NULL;
        } else {
            mutex_init(&c->lock);
            c->next = conns;
            conns = c;
        }
    }
    if (c)
        c->refs++;
    unlock(&table_lock);
    return c;
}

static void conn_put(conn *c)
{
    lock(&table_lock);
    c->refs--;
    unlock(&table_lock);
}

/* ---- opening ---- */

typedef struct {
    op o;
    struct smb2_create_reply r;
} create_op;

static void create_cb(struct smb2_context *smb2, int status, void *data,
                      void *arg)
{
    create_op *x = arg;

    if ((nts)status == SMB2_STATUS_PENDING)
        return;
    if (!status && data)
        x->r = *(struct smb2_create_reply *)data;
    plain_cb(smb2, status, data, &x->o);
}

static nts send_open(conn *c, const char *path, const smbfs_open_in *in,
                     create_op *x)
{
    struct smb2_create_request q;

    memset(x, 0, sizeof(*x));
    memset(&q, 0, sizeof(q));
    q.requested_oplock_level = SMB2_OPLOCK_LEVEL_NONE;
    q.impersonation_level = SMB2_IMPERSONATION_IMPERSONATION;
    q.desired_access = in->access;
    q.file_attributes = in->attributes;
    q.share_access = in->share;
    q.create_disposition = in->disposition;
    q.create_options = in->options;
    q.name = path;
    return run(c, smb2_cmd_create_async(c->smb2, &q, create_cb, x), &x->o);
}

static nts send_close(conn *c, const smb2_file_id id)
{
    struct smb2_close_request q;
    op o = { 0 };

    memset(&q, 0, sizeof(q));
    memcpy(q.file_id, id, SMB2_FD_SIZE);
    return run(c, smb2_cmd_close_async(c->smb2, &q, plain_cb, &o), &o);
}

/* Finds the file and takes its connection; done() gives it back. */
static nts begin(uint64_t handle, smbfile **result)
{
    smbfile *f;
    nts s;

    lock(&table_lock);
    for (f = files; f && f->handle != handle; f = f->next)
        ;
    if (f && !f->closing)
        f->busy++;
    else
        f = NULL;
    unlock(&table_lock);
    if (!f)
        return NTS_INVALID_HANDLE;

    lock(&f->c->lock);
    if (f->generation == f->c->generation && !f->c->forgotten) {
        s = wake(f->c);
        if (!s && f->generation == f->c->generation) {
            *result = f;
            return NTS_OK;
        }
    } else {
        s = f->c->forgotten ? NTS_DISCONNECTED : wake(f->c);
    }
    /* The connection was lost since the file was opened. For somebody who
     * only reads, open it again, if it's still the same file. A program that
     * writes has to hear about it. */
    if (!s && f->may_reopen) {
        create_op x;
        s = send_open(f->c, f->path, &f->in, &x);
        if (!s && !f->is_dir &&
            (x.r.last_write_time != f->written || x.r.end_of_file != f->size)) {
            send_close(f->c, x.r.file_id);
            s = NTS_DISCONNECTED;
        }
        if (!s) {
            memcpy(f->id, x.r.file_id, SMB2_FD_SIZE);
            f->generation = f->c->generation;
            *result = f;
            return NTS_OK;
        }
    }
    unlock(&f->c->lock);
    lock(&table_lock);
    f->busy--;
    unlock(&table_lock);
    return NTS_DISCONNECTED;
}

static nts done(smbfile *f, nts s)
{
    unlock(&f->c->lock);
    lock(&table_lock);
    f->busy--;
    unlock(&table_lock);
    return s;
}

nts smbfs_open(uint64_t owner, const char *server, const char *share,
               const char *path, const smbfs_open_in *in, smbfs_open_out *out)
{
    conn *c = conn_get(owner, server, share);
    smbfile *f = calloc(1, sizeof(*f));
    create_op x;
    int again;
    nts s;

    memset(out, 0, sizeof(*out));
    if (f)
        f->path = strdup(path);
    if (!c || !f || !f->path) {
        if (c)
            conn_put(c);
        if (f)
            free(f->path);
        free(f);
        return NTS_NO_MEMORY;
    }

    lock(&c->lock);
    for (again = 0; ; again++) {
        int fresh = !c->smb2;
        s = wake(c);
        if (s)
            break;
        s = send_open(c, path, in, &x);
        /* A connection that turned out to be dead: once more on a new one.
         * Not for "create, but only if it's new": the first try may have
         * worked, and then the second would say it exists. */
        if (s != NTS_DISCONNECTED || again || fresh || in->disposition == 2)
            break;
    }
    if (!s) {
        f->c = c;
        f->generation = c->generation;
        memcpy(f->id, x.r.file_id, SMB2_FD_SIZE);
        f->in = *in;
        f->in.disposition = SMB2_FILE_OPEN;
        f->is_dir = !!(x.r.file_attributes & SMB2_FILE_ATTRIBUTE_DIRECTORY);
        f->may_reopen = !(in->options & SMB2_FILE_DELETE_ON_CLOSE) &&
            !(in->access & (SMB2_FILE_WRITE_DATA | SMB2_FILE_APPEND_DATA |
                            SMB2_DELETE | SMB2_GENERIC_WRITE |
                            SMB2_GENERIC_ALL | SMB2_MAXIMUM_ALLOWED));
        f->written = x.r.last_write_time;
        f->size = x.r.end_of_file;
        if (in->disposition != SMB2_FILE_OPEN)
            c->epoch++;

        out->action = x.r.create_action;
        out->attributes = x.r.file_attributes;
        out->created = x.r.creation_time;
        out->accessed = x.r.last_access_time;
        out->written = x.r.last_write_time;
        out->changed = x.r.change_time;
        out->allocation = x.r.allocation_size;
        out->size = x.r.end_of_file;
    }
    unlock(&c->lock);
    if (s) {
        conn_put(c);
        free(f->path);
        free(f);
        return s;
    }
    lock(&table_lock);
    out->handle = f->handle = next_handle++;
    f->next = files;
    files = f;
    unlock(&table_lock);
    return NTS_OK;
}

nts smbfs_close(uint64_t handle)
{
    smbfile *f, **p;
    nts s = NTS_OK;

    lock(&table_lock);
    for (f = files; f && f->handle != handle; f = f->next)
        ;
    if (!f || f->closing) {
        unlock(&table_lock);
        return NTS_INVALID_HANDLE;
    }
    f->closing = 1;             /* nobody new gets it */
    unlock(&table_lock);

    /* Whoever still uses it holds the connection until done */
    lock(&f->c->lock);
    if (f->c->smb2 && f->generation == f->c->generation) {
        s = send_close(f->c, f->id);
        f->c->epoch++;          /* closing may delete it */
    }
    unlock(&f->c->lock);
    for (;;) {
        lock(&table_lock);
        if (!f->busy)
            break;
        unlock(&table_lock);
        lock(&f->c->lock);
        unlock(&f->c->lock);
    }
    for (p = &files; *p != f; p = &(*p)->next)
        ;
    *p = f->next;
    f->c->refs--;
    unlock(&table_lock);
    free(f->ahead);
    free(f->path);
    free(f);
    return s;
}

/* ---- reading and writing ---- */

static void read_cb(struct smb2_context *smb2, int status, void *data,
                    void *arg)
{
    op *o = arg;

    if ((nts)status == SMB2_STATUS_PENDING)
        return;
    if (!status && data)
        o->got = ((struct smb2_read_reply *)data)->data_length;
    plain_cb(smb2, status, data, o);
}

static nts send_read(smbfile *f, uint64_t offset, void *buffer, uint32_t length,
                     uint32_t *got)
{
    struct smb2_read_request q;
    uint32_t most = smb2_get_max_read_size(f->c->smb2);
    op o = { 0 };
    nts s;

    *got = 0;
    if (length > most)
        length = most;
    if (length > MAX_PIECE)
        length = MAX_PIECE;
    memset(&q, 0, sizeof(q));
    q.length = length;
    q.offset = offset;
    q.buf = buffer;
    memcpy(q.file_id, f->id, SMB2_FD_SIZE);
    s = run(f->c, smb2_cmd_read_async(f->c->smb2, &q, read_cb, &o), &o);
    if (!s)
        *got = o.got > length ? length : o.got;
    return s;
}

nts smbfs_read(uint64_t handle, uint64_t offset, void *buffer, uint32_t length,
               uint32_t *total)
{
    uint8_t *to = buffer;
    uint32_t got, tries = 0;
    smbfile *f;
    nts s;

    *total = 0;
again:
    s = begin(handle, &f);
    if (s)
        return s;
    while (length) {
        if (length < AHEAD / 2 && !f->is_dir) {
            uint64_t now = now_ms();
            int good = f->ahead && f->ahead_len &&
                       f->ahead_epoch == f->c->epoch &&
                       now - f->ahead_time < AHEAD_MS &&
                       offset >= f->ahead_at &&
                       offset < f->ahead_at + f->ahead_len;
            if (!good && offset == f->next_read) {
                /* From start to end: fetch a bigger piece at once */
                if (!f->ahead)
                    f->ahead = malloc(AHEAD);
                if (f->ahead) {
                    f->ahead_len = 0;
                    s = send_read(f, offset, f->ahead, AHEAD, &got);
                    if (s)
                        break;
                    f->ahead_at = offset;
                    f->ahead_len = got;
                    f->ahead_time = now;
                    f->ahead_epoch = f->c->epoch;
                    good = got > 0;
                    if (!good) {
                        s = NTS_END_OF_FILE;
                        break;
                    }
                }
            }
            if (good) {
                got = (uint32_t)(f->ahead_at + f->ahead_len - offset);
                if (got > length)
                    got = length;
                memcpy(to, f->ahead + (offset - f->ahead_at), got);
                goto took;
            }
        }
        s = send_read(f, offset, to, length, &got);
        if (s)
            break;
        if (!got) {
            s = NTS_END_OF_FILE;
            break;
        }
took:
        to += got;
        offset += got;
        length -= got;
        *total += got;
        f->next_read = offset;
    }
    done(f, s);
    if (s == NTS_DISCONNECTED && f->may_reopen && !tries++)
        goto again;
    if (s == NTS_END_OF_FILE && *total)
        s = NTS_OK;
    return s;
}

static void write_cb(struct smb2_context *smb2, int status, void *data,
                     void *arg)
{
    op *o = arg;

    if ((nts)status == SMB2_STATUS_PENDING)
        return;
    if (!status && data)
        o->got = ((struct smb2_write_reply *)data)->count;
    plain_cb(smb2, status, data, o);
}

nts smbfs_write(uint64_t handle, uint64_t offset, const void *buffer,
                uint32_t length, uint32_t *total)
{
    const uint8_t *from = buffer;
    smbfile *f;
    nts s = begin(handle, &f);

    *total = 0;
    if (s)
        return s;
    f->c->epoch++;
    while (length) {
        struct smb2_write_request q;
        uint32_t piece = length, most = smb2_get_max_write_size(f->c->smb2);
        op o = { 0 };

        if (piece > most)
            piece = most;
        if (piece > MAX_PIECE)
            piece = MAX_PIECE;
        memset(&q, 0, sizeof(q));
        q.length = piece;
        q.offset = offset;
        q.buf = from;
        memcpy(q.file_id, f->id, SMB2_FD_SIZE);
        s = run(f->c, smb2_cmd_write_async(f->c->smb2, &q, 0, write_cb, &o),
                &o);
        if (s)
            break;
        if (!o.got || o.got > piece) {
            s = NTS_DISCONNECTED;
            break;
        }
        from += o.got;
        offset += o.got;
        length -= o.got;
        *total += o.got;
    }
    return done(f, s);
}

nts smbfs_flush(uint64_t handle)
{
    struct smb2_flush_request q;
    op o = { 0 };
    smbfile *f;
    nts s = begin(handle, &f);

    if (s)
        return s;
    memset(&q, 0, sizeof(q));
    memcpy(q.file_id, f->id, SMB2_FD_SIZE);
    return done(f, run(f->c, smb2_cmd_flush_async(f->c->smb2, &q, plain_cb,
                                                  &o), &o));
}

/* ---- lists, properties ---- */

static void list_cb(struct smb2_context *smb2, int status, void *data,
                    void *arg)
{
    struct smb2_query_directory_reply *r = data;
    op *o = arg;

    if ((nts)status == SMB2_STATUS_PENDING)
        return;
    if (!status && r) {
        o->got = r->output_buffer_length;
        if (o->got > o->room)
            o->got = o->room;
        if (o->got)
            memcpy(o->out, r->output_buffer, o->got);
    }
    plain_cb(smb2, status, data, o);
}

nts smbfs_list(uint64_t handle, uint8_t info_class, uint8_t flags,
               const char *pattern, void *buffer, uint32_t length,
               uint32_t *got)
{
    struct smb2_query_directory_request q;
    op o = { 0 };
    smbfile *f;
    nts s = begin(handle, &f);

    *got = 0;
    if (s)
        return s;
    if (length > 65536)
        length = 65536;
    memset(&q, 0, sizeof(q));
    q.file_information_class = info_class;
    q.flags = flags;
    memcpy(q.file_id, f->id, SMB2_FD_SIZE);
    q.output_buffer_length = length;
    q.name = pattern && pattern[0] ? pattern : "*";
    o.out = buffer;
    o.room = length;
    s = run(f->c, smb2_cmd_query_directory_async(f->c->smb2, &q, list_cb, &o),
            &o);
    *got = o.got;
    return done(f, s);
}

static void query_cb(struct smb2_context *smb2, int status, void *data,
                     void *arg)
{
    struct smb2_query_info_reply *r = data;
    op *o = arg;

    if ((nts)status == SMB2_STATUS_PENDING)
        return;
    if ((!status || (nts)status == NTS_BUFFER_OVERFLOW) && r &&
        r->output_buffer) {
        o->got = r->output_buffer_length;
        if (o->got > o->room)
            o->got = o->room;
        memcpy(o->out, r->output_buffer, o->got);
        smb2_free_data(smb2, r->output_buffer);
    }
    plain_cb(smb2, status, data, o);
}

nts smbfs_query(uint64_t handle, uint8_t type, uint8_t info_class,
                uint32_t extra, void *buffer, uint32_t length, uint32_t *got)
{
    struct smb2_query_info_request q;
    op o = { 0 };
    smbfile *f;
    nts s = begin(handle, &f);

    *got = 0;
    if (s)
        return s;
    if (length > 65536)
        length = 65536;
    memset(&q, 0, sizeof(q));
    q.info_type = type;
    q.file_info_class = info_class;
    q.output_buffer_length = length;
    q.additional_information = extra;
    memcpy(q.file_id, f->id, SMB2_FD_SIZE);
    o.out = buffer;
    o.room = length;
    s = run(f->c, smb2_cmd_query_info_async(f->c->smb2, &q, query_cb, &o), &o);
    *got = o.got;
    return done(f, s);
}

nts smbfs_set(uint64_t handle, uint8_t type, uint8_t info_class,
              uint32_t extra, const void *buffer, uint32_t length)
{
    struct smb2_set_info_request q;
    op o = { 0 };
    smbfile *f;
    nts s = begin(handle, &f);

    if (s)
        return s;
    f->c->epoch++;
    memset(&q, 0, sizeof(q));
    q.info_type = type;
    q.file_info_class = info_class;
    q.buffer_length = length;
    q.buffer_offset = 64 + 32;
    q.additional_information = extra;
    memcpy(q.file_id, f->id, SMB2_FD_SIZE);
    q.input_data = (void *)buffer;
    return done(f, run(f->c, smb2_cmd_set_info_async(f->c->smb2, &q, plain_cb,
                                                     &o), &o));
}

nts smbfs_rename(uint64_t handle, const char *new_path, int replace)
{
    struct smb2_utf16 *w = smb2_utf8_to_utf16(new_path);
    uint32_t bytes, size;
    uint8_t *b;
    nts s;

    if (!w)
        return NTS_NO_MEMORY;
    bytes = (uint32_t)w->len * 2;
    size = 20 + bytes < 24 ? 24 : 20 + bytes;
    b = calloc(1, size);
    if (!b) {
        free(w);
        return NTS_NO_MEMORY;
    }
    b[0] = replace ? 1 : 0;     /* then 7 empty bytes and an empty handle */
    b[16] = (uint8_t)bytes;
    b[17] = (uint8_t)(bytes >> 8);
    b[18] = (uint8_t)(bytes >> 16);
    memcpy(b + 20, w->val, bytes);
    s = smbfs_set(handle, SMB2_0_INFO_FILE, 10, 0, b, size);
    free(b);
    free(w);
    return s;
}

nts smbfs_lock(uint64_t handle, uint64_t offset, uint64_t length,
               uint32_t flags)
{
    struct smb2_lock_request q;
    struct smb2_lock_element e;
    op o = { 0 };
    smbfile *f;
    nts s = begin(handle, &f);

    if (s)
        return s;
    memset(&q, 0, sizeof(q));
    memset(&e, 0, sizeof(e));
    e.offset = offset;
    e.length = length;
    e.flags = flags & 4 ? 4 : (flags & 3) | 0x10;       /* fail, don't wait */
    q.lock_count = 1;
    memcpy(q.file_id, f->id, SMB2_FD_SIZE);
    q.locks = &e;
    s = run(f->c, smb2_cmd_lock_async(f->c->smb2, &q, plain_cb, &o), &o);
    if (!s)
        f->may_reopen = 0;      /* a new connection wouldn't have the lock */
    return done(f, s);
}

/* ---- servers ---- */

static void get_state(struct smb2_context *smb2, smbfs_state *state)
{
    if (state)
        smb2_get_session_state(smb2, &state->dialect, &state->is_signed,
                               &state->is_encrypted, &state->is_guest);
}

nts smbfs_check(uint64_t owner, const char *server, const char *share,
                smbfs_state *state)
{
    conn *c = conn_get(owner, server, share);
    nts s;

    if (!c)
        return NTS_NO_MEMORY;
    lock(&c->lock);
    s = wake(c);
    if (!s)
        get_state(c->smb2, state);
    unlock(&c->lock);
    conn_put(c);
    return s;
}

nts smbfs_try_login(const char *server, const char *share,
                    const smbfs_login *login, smbfs_state *state)
{
    struct smb2_context *smb2;
    nts s = dial(server, share, login, &smb2);

    if (!s) {
        get_state(smb2, state);
        smb2_destroy_context(smb2);
    }
    return s;
}

void smbfs_forget(uint64_t owner, const char *server, const char *share)
{
    conn *c;

    lock(&table_lock);
    for (c = conns; c; c = c->next) {
        if (c->owner == owner &&
            (!server || !strcasecmp(c->server, server)) &&
            (!share || !strcasecmp(c->share, share)))
            c->forgotten = 1;
    }
    unlock(&table_lock);
    sweep();
}

int smbfs_open_files(uint64_t owner, const char *server, const char *share)
{
    smbfile *f;
    int n = 0;

    lock(&table_lock);
    for (f = files; f; f = f->next) {
        if (f->c->owner == owner && !strcasecmp(f->c->server, server) &&
            !strcasecmp(f->c->share, share))
            n++;
    }
    unlock(&table_lock);
    return n;
}

typedef struct {
    op o;
    smbfs_share_cb found;
    void *arg;
} shares_op;

static void shares_cb(struct smb2_context *smb2, int status, void *data,
                      void *arg)
{
    struct srvsvc_NetrShareEnum_rep *r = data;
    shares_op *x = arg;
    uint32_t i;

    if (status || !r) {
        x->o.status = NTS_ACCESS_DENIED;
    } else {
        struct srvsvc_SHARE_INFO_1_CONTAINER *l = &r->ses.ShareInfo.Level1;
        for (i = 0; l->Buffer && i < l->EntriesRead; i++) {
            struct srvsvc_SHARE_INFO_1 *e = &l->Buffer->share_info_1[i];
            if ((e->type & 3) == SHARE_TYPE_DISKTREE &&
                !(e->type & SHARE_TYPE_HIDDEN) && e->netname.utf8)
                x->found(x->arg, e->netname.utf8,
                         e->remark.utf8 ? e->remark.utf8 : "");
        }
        smb2_free_data(smb2, r);
        x->o.status = NTS_OK;
    }
    x->o.done = 1;
}

nts smbfs_shares(uint64_t owner, const char *server, smbfs_share_cb found,
                 void *arg)
{
    struct smb2_context *smb2;
    smbfs_login login;
    shares_op x;
    nts s;

    memset(&login, 0, sizeof(login));
    if (host.get_login)
        host.get_login(owner, server, &login);
    s = dial(server, "IPC$", &login, &smb2);
    memset(&login, 0, sizeof(login));
    if (s)
        return s;
    smb2_set_passthrough(smb2, 0);
    memset(&x, 0, sizeof(x));
    x.found = found;
    x.arg = arg;
    if (smb2_share_enum_async(smb2, SHARE_INFO_1, shares_cb, &x) < 0 ||
        !pump(smb2, &x.o, CONNECT_MS))
        x.o.status = NTS_DISCONNECTED;
    s = x.o.status;
    x.o.done = 1;
    smb2_destroy_context(smb2);
    return s;
}

/* ---- start and end ---- */

void smbfs_init(const smbfs_host *h)
{
    host = *h;
    mutex_init(&table_lock);
}

void smbfs_stop(void)
{
    stopping = 1;
}

void smbfs_exit(void)
{
    stopping = 1;
    while (files)
        smbfs_close(files->handle);
    while (conns) {
        conn *c = conns;
        conns = c->next;
        conn_free(c);
    }
}
