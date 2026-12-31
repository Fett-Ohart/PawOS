/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A small SMB 3 server: always encrypted, always with a password
 *
 * After Microsoft's open MS-SMB2, MS-FSCC and MS-SRVS.
 *
 * How it stays safe:
 *  - Every length and place that comes from outside goes through slice().
 *  - Every answer is written by put*(), which knows where the buffer ends.
 *  - Before somebody signed in they get 64 KB of memory and two commands.
 *    After that only encrypted messages count, each number of a message once.
 *  - What a handle may do was decided when it was opened, and is asked again
 *    each time.
 */
#include <stdlib.h>
#include <string.h>
#include "server.h"
#include "secrets.h"
#include "compat.h"
#include "aes128ccm.h"
#undef close    /* compat.h makes it closesocket */

#define FRAME_FIRST     0x10000u        /* before signing in */
#define IO_MAX          0x100000u       /* one read or write */
#define FRAME_MAX       (IO_MAX + 0x20000u)
#define ANSWER_MAX      (2 * IO_MAX + 0x20000u)
#define FILES_MAX       2048
#define TREES_MAX       64
#define CREDITS_MAX     128             /* so 8 MB at most wait for a slow drive */
#define WINDOW          4096            /* message numbers, in bits */
#define PIPE_MAX        0x8000

#define HEAD            64
#define ALL_ONES        0xffffffffffffffffull

enum { NEGOTIATE, SESSION_SETUP, LOGOFF, TREE_CONNECT, TREE_DISCONNECT, CREATE,
       CLOSE, FLUSH, READ, WRITE, LOCK, IOCTL, CANCEL, ECHO, QUERY_DIRECTORY,
       CHANGE_NOTIFY, QUERY_INFO, SET_INFO, OPLOCK_BREAK };

/* What a handle may do */
#define MAY_READ        0x000001u
#define MAY_WRITE       0x000002u
#define MAY_APPEND      0x000004u
#define MAY_READ_EA     0x000008u
#define MAY_WRITE_EA    0x000010u
#define MAY_EXECUTE     0x000020u
#define MAY_READ_INFO   0x000080u
#define MAY_WRITE_INFO  0x000100u
#define MAY_DELETE      0x010000u
#define MAY_ALL         0x1f01ffu
#define MAY_ONLY_READ   0x1200a9u
#define MAY_CHANGE      (MAY_ALL & ~MAY_ONLY_READ)

#define OPT_DIRECTORY   0x00000001u
#define OPT_NO_DIRECTORY 0x00000040u
#define OPT_DELETE      0x00001000u
#define ATTR_DIRECTORY  0x10u

typedef struct {
    int used, pipe;
    ps_share share;
} tree;

typedef struct {
    int used;
    unsigned generation, tree;
    uint32_t access;
    void *handle;               /* not for a pipe */
    int directory;
    uint16_t name[PS_NAME_MAX];
    unsigned length;
    /* The listing of a folder */
    uint16_t pattern[256];
    unsigned pattern_length;
    int listing;                /* 1 begun, 2 something was found */
    int kept;                   /* entry didn't fit the last time */
    ps_entry entry;
    /* What's waiting in a pipe */
    uint8_t *pipe;
    unsigned pipe_size, pipe_at;
} file;

typedef struct {
    const ps_config *config;
    const ps_host *host;
    void *me;

    uint8_t *in, *out;
    size_t in_room, out_room, at;       /* at: where the answer goes on */
    int full;                           /* an answer didn't fit */

    int step;                   /* 0 new, 1 we agreed on a version, 2 inside */
    unsigned dialect;
    uint32_t said_capabilities;
    uint8_t client_guid[16];
    uint32_t client_capabilities;
    uint16_t client_mode;
    uint16_t dialects[64];
    unsigned dialect_count;
    uint8_t hash[64], login_hash[64];
    ps_login login;
    int tries;

    uint64_t session, nonce;
    uint8_t key_in[16], key_out[16], key_sign[16];
    int leave, fuzz;

    uint64_t lowest;
    uint8_t seen[WINDOW / 8];
    int credits;

    tree trees[TREES_MAX];
    file *files[FILES_MAX];
    unsigned generation;

    /* Requests on a string: the next one means the file of the last one */
    uint64_t chain_session;
    uint32_t chain_tree;
    uint8_t chain_file[16];
    nts chain_status;
} server;

typedef struct {
    const uint8_t *p;           /* the header */
    unsigned size;              /* of header and body */
    unsigned command, charge, asked;
    uint32_t flags, tree_id;
    uint64_t id, session;
    tree *tree;
} request;

/* ---- reading and writing ---- */

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p)
{
    return get16(p) | (uint32_t)get16(p + 2) << 16;
}
static uint64_t get64(const uint8_t *p)
{
    return get32(p) | (uint64_t)get32(p + 4) << 32;
}
static void set16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void set32(uint8_t *p, uint32_t v)
{
    set16(p, v & 0xffff); set16(p + 2, v >> 16);
}
static void set64(uint8_t *p, uint64_t v)
{
    set32(p, (uint32_t)v); set32(p + 4, (uint32_t)(v >> 32));
}

/* A piece of the request, or NULL if any of it would be outside */
static const uint8_t *slice(const request *r, uint32_t where, uint32_t size)
{
    if (where < HEAD || where > r->size || size > r->size - where)
        return NULL;
    return r->p + where;
}

/* The body, if it has at least size bytes and says its right number */
static const uint8_t *body(const request *r, unsigned size, unsigned said)
{
    const uint8_t *p = slice(r, HEAD, size);
    return p && get16(p) == said ? p : NULL;
}

/* Room in the answer, filled with zeros, or NULL */
static uint8_t *room(server *s, size_t size)
{
    uint8_t *p;
    if (size > s->out_room - s->at) {
        s->full = 1;
        return NULL;
    }
    p = s->out + s->at;
    memset(p, 0, size);
    s->at += size;
    return p;
}
static void put(server *s, const void *what, size_t size)
{
    uint8_t *p = room(s, size);
    if (p && size)
        memcpy(p, what, size);
}
static void put8(server *s, unsigned v)
{
    uint8_t b = (uint8_t)v;
    put(s, &b, 1);
}
static void put16(server *s, unsigned v)
{
    uint8_t b[2]; set16(b, v); put(s, b, 2);
}
static void put32(server *s, uint32_t v)
{
    uint8_t b[4]; set32(b, v); put(s, b, 4);
}
static void put64(server *s, uint64_t v)
{
    uint8_t b[8]; set64(b, v); put(s, b, 8);
}
static void put_name(server *s, const uint16_t *name, unsigned length)
{
    while (length--)
        put16(s, *name++);
}
static void put_times(server *s, const ps_info *i)
{
    put64(s, i->created); put64(s, i->accessed);
    put64(s, i->written); put64(s, i->changed);
}

static unsigned length16(const uint16_t *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    return n;
}
static uint16_t lower(uint16_t c)
{
    return (c >= 'A' && c <= 'Z') ||
           (c >= 0xc0 && c <= 0xde && c != 0xd7) ? (uint16_t)(c + 32) : c;
}
static int same_name(const uint16_t *a, unsigned an, const uint16_t *b,
                     unsigned bn)
{
    if (an != bn)
        return 0;
    while (an--)
        if (lower(*a++) != lower(*b++))
            return 0;
    return 1;
}
static int is_text(const uint16_t *a, unsigned n, const char *text)
{
    for (; n && *text; n--, a++, text++)
        if (lower(*a) != (uint8_t)*text)
            return 0;
    return !n && !*text;
}

/* A path from outside. Only plain names may pass. */
static nts read_path(const uint8_t *p, uint32_t size, uint16_t *out,
                     unsigned *length)
{
    unsigned n = size / 2, i, part = 0;

    if (size & 1 || n >= PS_NAME_MAX)
        return PS_NAME_INVALID;
    for (i = 0; i < n; i++)
        out[i] = get16(p + i * 2);
    out[n] = 0;
    *length = n;
    for (i = 0; i <= n; i++) {
        uint16_t c = i < n ? out[i] : '\\';
        if (c == '\\') {
            unsigned l = i - part;
            if (!n)
                return PS_OK;
            /* Empty parts, ".", "..", and names that Windows would shorten */
            if (!l || l > 255 || out[i - 1] == '.' || out[i - 1] == ' ')
                return PS_NAME_INVALID;
            part = i + 1;
        } else if (c < 32 || c == '/' || c == ':' || c == '*' || c == '?' ||
                   c == '"' || c == '<' || c == '>' || c == '|') {
            return PS_NAME_INVALID;
        }
    }
    return PS_OK;
}

/* * and ?, and what Windows makes of them: < like *, > like ?, " like a dot */
static int fits(const uint16_t *p, unsigned pn, const uint16_t *n, unsigned nn)
{
    unsigned i = 0, j = 0, star = ~0u, mark = 0;

    if (pn == 3 && p[0] == '*' && p[1] == '.' && p[2] == '*')
        return 1;
    while (j < nn) {
        if (i < pn && (p[i] == '*' || p[i] == '<')) {
            star = i++;
            mark = j;
        } else if (i < pn && (p[i] == '?' || p[i] == '>' ||
                   (p[i] == '"' && n[j] == '.') || lower(p[i]) == lower(n[j]))) {
            i++;
            j++;
        } else if (star != ~0u) {
            i = star + 1;
            j = ++mark;
        } else {
            return 0;
        }
    }
    while (i < pn && (p[i] == '*' || p[i] == '<' || p[i] == '>' ||
                      p[i] == '"' || p[i] == '?'))
        i++;
    return i == pn;
}

/* ---- handles ---- */

static file *find_file(server *s, const request *r, const uint8_t id[16])
{
    uint32_t n;
    file *f;

    if (get64(id) == ALL_ONES && get64(id + 8) == ALL_ONES)
        id = s->chain_file;
    n = get32(id);
    if (n >= FILES_MAX || !(f = s->files[n]) ||
        get32(id + 4) != f->generation || get64(id + 8) != get64(id) ||
        &s->trees[f->tree] != r->tree)
        return NULL;
    memcpy(s->chain_file, id, 16);
    return f;
}

static void drop_file(server *s, unsigned n)
{
    file *f = s->files[n];
    if (!f)
        return;
    s->files[n] = NULL;
    if (f->handle)
        s->host->close(s->me, f->handle);
    free(f->pipe);
    free(f);
}

static void drop_tree(server *s, unsigned t)
{
    unsigned n;
    for (n = 0; n < FILES_MAX; n++)
        if (s->files[n] && s->files[n]->tree == t)
            drop_file(s, n);
    memset(&s->trees[t], 0, sizeof(s->trees[t]));
}

/* ---- before somebody is inside ---- */

static nts do_negotiate(server *s, const request *r)
{
    const uint8_t *b = body(r, 36, 36), *list, *c;
    unsigned count, i, best = 0, ccm = 0, sha = 0;
    uint32_t where, left;
    uint8_t *p;

    if (!b || s->step)
        return PS_INVALID_PARAMETER;
    count = get16(b + 2);
    if (!count || count > 64 || !(list = slice(r, HEAD + 36, count * 2)))
        return PS_INVALID_PARAMETER;
    s->client_mode = get16(b + 4);
    s->client_capabilities = get32(b + 8);
    memcpy(s->client_guid, b + 12, 16);
    s->dialect_count = count;
    for (i = 0; i < count; i++) {
        unsigned d = s->dialects[i] = get16(list + i * 2);
        if ((d == 0x300 || d == 0x302 || d == 0x311) && d > best)
            best = d;
    }
    if (!best)
        return PS_NOT_SUPPORTED;

    if (best == 0x311) {
        /* What else they can do: a list, each thing on a multiple of 8 */
        where = get32(b + 28);
        for (i = get16(b + 32); i; i--) {
            uint32_t size;
            if (where & 7 || !(c = slice(r, where, 8)))
                return PS_INVALID_PARAMETER;
            size = get16(c + 2);
            if (!(list = slice(r, where + 8, size)))
                return PS_INVALID_PARAMETER;
            if ((get16(c) == 1 && size >= 4) || (get16(c) == 2 && size >= 2)) {
                unsigned skip = get16(c) == 1 ? 4 : 2, n = get16(list);
                if (n * 2 > size - skip)
                    return PS_INVALID_PARAMETER;
                for (left = 0; left < n; left++)
                    if (get16(list + skip + left * 2) == 1)
                        *(get16(c) == 1 ? &sha : &ccm) = 1;
            }
            where += 8 + ((size + 7) & ~7u);
        }
        if (!sha)
            return 0xC05D0000u; /* no way to protect the first words */
    } else {
        ccm = s->client_capabilities & 0x40;
    }
    /* Whoever can't encrypt has to stay outside */
    if (!ccm)
        return PS_NOT_SUPPORTED;

    s->dialect = best;
    s->said_capabilities = 0x4 | (best == 0x311 ? 0 : 0x40);
    s->step = 1;

    put16(s, 65);
    put16(s, 3);                        /* signing: can and must */
    put16(s, best);
    put16(s, best == 0x311 ? 2 : 0);
    put(s, s->config->guid, 16);
    put32(s, s->said_capabilities);
    put32(s, IO_MAX); put32(s, IO_MAX); put32(s, IO_MAX);
    put64(s, s->host->now(s->me));
    put64(s, 0);
    put16(s, HEAD + 64);
    put16(s, sizeof(ps_first_token));
    put32(s, best == 0x311 ? HEAD + 64 + 32 : 0);
    put(s, ps_first_token, sizeof(ps_first_token));
    if (best == 0x311) {
        put16(s, 0);
        put16(s, 1); put16(s, 38); put32(s, 0);
        put16(s, 1); put16(s, 32); put16(s, 1);
        if ((p = room(s, 32)))
            s->host->random(s->me, p, 32);
        put16(s, 0);
        put16(s, 2); put16(s, 4); put32(s, 0);
        put16(s, 1); put16(s, 1);
    }
    return PS_OK;
}

static nts do_login(server *s, const request *r)
{
    const uint8_t *b = body(r, 24, 25), *blob;
    uint8_t out[1024], key[16];
    unsigned out_size;
    nts status;

    if (!b || s->step != 1 || b[2] & 1)
        return PS_REQUEST_REFUSED;
    if (!(blob = slice(r, get16(b + 12), get16(b + 14))))
        return PS_INVALID_PARAMETER;
    if (!s->session) {
        s->host->random(s->me, &s->session, 8);
        s->session = (s->session & 0x7fffffffffffffffull) | 1;
        memcpy(s->login_hash, s->hash, 64);
    } else if (r->session != s->session) {
        return PS_NO_SUCH_SESSION;
    }
    ps_hash_more(s->login_hash, r->p, r->size);

    status = ps_login_step(s->config, s->me, &s->login, blob, get16(b + 14),
                           out, &out_size, key);
    if (status == PS_OK) {
        const uint8_t *h = s->login_hash;
        if (s->dialect == 0x311) {
            ps_derive(key, "SMBSigningKey", 14, h, 64, s->key_sign);
            ps_derive(key, "SMBC2SCipherKey", 16, h, 64, s->key_in);
            ps_derive(key, "SMBS2CCipherKey", 16, h, 64, s->key_out);
        } else {
            ps_derive(key, "SMB2AESCMAC", 12, "SmbSign", 8, s->key_sign);
            ps_derive(key, "SMB2AESCCM", 11, "ServerIn ", 10, s->key_in);
            ps_derive(key, "SMB2AESCCM", 11, "ServerOut", 10, s->key_out);
        }
        ps_wipe(key, 16);
        s->host->signed_in(s->me, 1);
    } else if (status != PS_MORE_PROCESSING) {
        s->host->signed_in(s->me, 0);
        s->session = 0;
        memset(&s->login, 0, sizeof(s->login));
        if (++s->tries >= 5)
            s->leave = 1;
        return PS_LOGON_FAILURE;
    }
    put16(s, 9);
    put16(s, status ? 0 : 4);           /* everything has to be encrypted */
    put16(s, HEAD + 8);
    put16(s, out_size);
    put(s, out, out_size);
    return status;
}

/* ---- the list of shares: a little DCE/RPC ---- */

static void put_ndr_text(server *s, const uint16_t *text)
{
    unsigned n = length16(text) + 1;
    put32(s, n); put32(s, 0); put32(s, n);
    put_name(s, text, n);
    if (n & 1)
        put16(s, 0);
}

static void rpc_head(server *s, unsigned kind, const uint8_t *call,
                     unsigned flags)
{
    put8(s, 5); put8(s, 0); put8(s, kind); put8(s, flags);
    put32(s, 0x10);
    put16(s, 0); put16(s, 0);           /* the size comes later */
    put(s, call, 4);
}

#define RPC_PIECE 4256

/* A question on the pipe. The answer waits in f->pipe. */
static nts rpc(server *s, file *f, const uint8_t *q, unsigned size)
{
    static const uint8_t ndr[20] = {
        0x04, 0x5d, 0x88, 0x8a, 0xeb, 0x1c, 0xc9, 0x11, 0x9f, 0xe8, 0x08, 0x00,
        0x2b, 0x10, 0x48, 0x60, 2, 0, 0, 0
    };
    static const uint16_t ipc[] = { 'I', 'P', 'C', '$', 0 }, none[] = { 0 };
    size_t start = s->at, from, i;
    unsigned n, count = 0, opnum;
    uint8_t *made = NULL, *keep;
    nts status = PS_OK;
    ps_share share;

    if (size < 24 || size > PIPE_MAX || q[0] != 5 || q[3] != 3 ||
        get16(q + 8) != size)
        return PS_INVALID_PARAMETER;
    free(f->pipe);
    f->pipe = NULL;
    f->pipe_size = f->pipe_at = 0;

    if (q[2] == 11) {
        /* Hello: yes to every list that knows the usual way of writing */
        unsigned items, at = 28, k;
        if (size < 28 || !(items = q[24]) || items > 16)
            return PS_INVALID_PARAMETER;
        rpc_head(s, 12, q + 12, 3);
        put16(s, 4280); put16(s, 4280); put32(s, 0x1234);
        put16(s, 13); put(s, "\\PIPE\\srvsvc", 13); put8(s, 0);
        put32(s, items);
        for (k = 0; k < items; k++) {
            unsigned ways, w, good = 0;
            if (size - at < 24)
                goto bad;
            ways = q[at + 2];
            at += 24;
            for (w = 0; w < ways; w++, at += 20) {
                if (size - at < 20)
                    goto bad;
                if (w == 0 && !memcmp(q + at, ndr, 20))
                    good = 1;
            }
            put16(s, good ? 0 : 2); put16(s, good ? 0 : 2);
            if (good)
                put(s, ndr, 20);
            else
                room(s, 20);
        }
        if (!s->full)
            set16(s->out + start + 8, (unsigned)(s->at - start));
    } else if (q[2] == 0) {
        opnum = get16(q + 22);
        if (opnum == 15) {
            /* NetrShareEnum: \\server, then the level */
            unsigned at = 24, letters, level;
            if (size < 28)
                goto bad;
            if (get32(q + at)) {
                if (size < 40)
                    goto bad;
                letters = get32(q + 36);
                if (letters > 512 || size - 40 < ((letters * 2 + 3) & ~3u) + 4)
                    goto bad;
                at = 40 + ((letters * 2 + 3) & ~3u);
            } else {
                at = 28;
            }
            if (size - at < 4)
                goto bad;
            level = get32(q + at);
            put32(s, level); put32(s, level);
            put32(s, 0x20000);
            if (level > 1) {
                put32(s, 0); put32(s, 0); put32(s, 0); put32(s, 0);
                put32(s, 124);          /* no such level */
            } else {
                while (count < PS_SHARES_MAX &&
                       !s->host->share(s->me, count, &share))
                    count++;
                put32(s, count + 1); put32(s, 0x20004); put32(s, count + 1);
                for (n = 0; n <= count; n++) {
                    put32(s, 0x20008 + n * 8);
                    if (level) {
                        put32(s, n == count ? 0x80000003u : 0);
                        put32(s, 0x2000c + n * 8);
                    }
                }
                for (n = 0; n <= count; n++) {
                    memset(&share, 0, sizeof(share));
                    if (n < count)
                        s->host->share(s->me, n, &share);
                    share.name[80] = share.remark[80] = 0;
                    put_ndr_text(s, n == count ? ipc : share.name);
                    if (level)
                        put_ndr_text(s, n == count ? none : share.remark);
                }
                put32(s, count + 1); put32(s, 0); put32(s, 0);
            }
        } else {
            rpc_head(s, 3, q + 12, 0x23);
            put32(s, 0); put16(s, get16(q + 20)); put16(s, 0);
            put32(s, 0x1c010002);       /* not something we do */
            put32(s, 0);
            if (!s->full)
                set16(s->out + start + 8, (unsigned)(s->at - start));
            goto keep_it;
        }
        /* Cut it into pieces, each with its own head */
        n = (unsigned)(s->at - start);
        if (s->full || !(made = malloc(n)))
            goto bad;
        memcpy(made, s->out + start, n);
        s->at = start;
        for (i = 0; i < n; i += RPC_PIECE) {
            unsigned part = n - i > RPC_PIECE ? RPC_PIECE : (unsigned)(n - i);
            from = s->at;
            rpc_head(s, 2, q + 12, (i ? 0 : 1) | (i + part == n ? 2 : 0));
            put32(s, n - (unsigned)i); put16(s, get16(q + 20)); put16(s, 0);
            put(s, made + i, part);
            if (!s->full)
                set16(s->out + from + 8, (unsigned)(s->at - from));
        }
    } else {
        goto bad;
    }
keep_it:
    n = (unsigned)(s->at - start);
    if (s->full || !(keep = malloc(n)))
        goto bad;
    memcpy(keep, s->out + start, n);
    f->pipe = keep;
    f->pipe_size = n;
    goto done;
bad:
    status = PS_INVALID_PARAMETER;
done:
    free(made);
    s->at = start;
    s->full = 0;
    return status;
}

static nts read_pipe(server *s, file *f, uint32_t most, uint32_t *got)
{
    unsigned left = f->pipe_size - f->pipe_at;

    *got = 0;
    if (!left)
        return 0xC00000D9u;             /* nothing in the pipe */
    *got = left < most ? left : most;
    put(s, f->pipe + f->pipe_at, *got);
    f->pipe_at += *got;
    return f->pipe_at < f->pipe_size ? PS_BUFFER_OVERFLOW : PS_OK;
}

/* ---- commands ---- */

static nts do_tree(server *s, const request *r, uint32_t *tree_id)
{
    const uint8_t *b = body(r, 8, 9), *p;
    uint16_t path[300];
    unsigned n, i, t, from = 0;
    ps_share share;
    int pipe, found = 0;

    if (!b || !(p = slice(r, get16(b + 4), get16(b + 6))) || get16(b + 6) & 1)
        return PS_INVALID_PARAMETER;
    n = get16(b + 6) / 2;
    if (n > 299)
        return PS_BAD_NETWORK_NAME;
    for (i = 0; i < n; i++) {
        path[i] = get16(p + i * 2);
        if (path[i] == '\\')
            from = i + 1;
    }
    memset(&share, 0, sizeof(share));
    pipe = is_text(path + from, n - from, "ipc$");
    for (i = 0; !pipe && !found && i < PS_SHARES_MAX; i++) {
        if (s->host->share(s->me, i, &share))
            break;
        share.name[80] = 0;
        found = same_name(share.name, length16(share.name), path + from,
                          n - from);
    }
    if (!pipe && !found)
        return PS_BAD_NETWORK_NAME;
    for (t = 0; t < TREES_MAX && s->trees[t].used; t++)
        ;
    if (t == TREES_MAX)
        return PS_NO_RESOURCES;
    s->trees[t].used = 1;
    s->trees[t].pipe = pipe;
    s->trees[t].share = share;
    *tree_id = s->chain_tree = t + 1;
    put16(s, 16);
    put8(s, pipe ? 2 : 1); put8(s, 0);
    put32(s, pipe ? 0x30 : 0);          /* nobody keeps copies of a pipe */
    put32(s, 0);
    put32(s, share.read_only ? MAY_ONLY_READ : MAY_ALL);
    return PS_OK;
}

/* "Everything", "reading" and so on, in single rights */
static uint32_t plain_access(uint32_t a, int read_only)
{
    if (a & 0x80000000u) a |= 0x120089u;
    if (a & 0x40000000u) a |= 0x120116u;
    if (a & 0x20000000u) a |= 0x1200a0u;
    if (a & 0x10000000u) a |= MAY_ALL;
    if (a & 0x02000000u) a |= read_only ? MAY_ONLY_READ : MAY_ALL;
    return a & MAY_ALL;
}

static nts do_create(server *s, const request *r)
{
    const uint8_t *b = body(r, 56, 57), *p;
    uint32_t access, disposition, options, action = 1;
    unsigned n;
    file *f;
    nts status;
    ps_info info;

    if (!b)
        return PS_INVALID_PARAMETER;
    p = get16(b + 46) ? slice(r, get16(b + 44), get16(b + 46)) : b;
    if (!p || (get32(b + 52) && !slice(r, get32(b + 48), get32(b + 52))))
        return PS_INVALID_PARAMETER;
    for (n = 0; n < FILES_MAX && s->files[n]; n++)
        ;
    if (n == FILES_MAX || !(f = calloc(1, sizeof(*f))))
        return PS_NO_RESOURCES;
    f->tree = (unsigned)(r->tree - s->trees);
    memset(&info, 0, sizeof(info));

    if (r->tree->pipe) {
        uint16_t name[8];
        unsigned i, l = get16(b + 46) / 2;
        for (i = 0; i < l && i < 8; i++)
            name[i] = get16(p + i * 2);
        if (l != 6 || !is_text(name, 6, "srvsvc")) {
            free(f);
            return PS_NAME_NOT_FOUND;
        }
        f->access = MAY_READ | MAY_WRITE | MAY_READ_INFO;
        info.attributes = 0x80;
        info.allocated = 4096;
    } else {
        int read_only = r->tree->share.read_only;
        status = read_path(p, get16(b + 46), f->name, &f->length);
        access = plain_access(get32(b + 24), read_only);
        disposition = get32(b + 36);
        options = get32(b + 40) & (OPT_DIRECTORY | OPT_NO_DIRECTORY |
                                   OPT_DELETE | 2 | 4);
        if (!status && (disposition > 5 || !access ||
                        (options & 0x41) == 0x41))
            status = PS_INVALID_PARAMETER;
        if (!status && options & OPT_DELETE && !(access & MAY_DELETE))
            status = PS_ACCESS_DENIED;
        /* Only looking: nothing may be made, emptied or changed. "Open or
         * make" is fine as long as it's there. */
        if (!status && read_only) {
            if (access & MAY_CHANGE || (disposition != 1 && disposition != 3))
                status = PS_ACCESS_DENIED;
            disposition = 1;
        }
        /* The shared folder itself stays */
        if (!status && !f->length && (options & OPT_DELETE ||
                                      (disposition != 1 && disposition != 3)))
            status = PS_ACCESS_DENIED;
        if (!status && !f->length)
            access &= ~MAY_DELETE;
        if (!status)
            status = s->host->open(s->me, r->tree->share.data, f->name,
                                   f->length, access & ~0xc0000u,
                                   get32(b + 28) & 0x31a7u,
                                   get32(b + 32) & 7, disposition, options,
                                   &f->handle, &action);
        if (!status && (status = s->host->info(s->me, f->handle, &info)))
            s->host->close(s->me, f->handle);
        if (status) {
            free(f);
            return status;
        }
        f->access = access;
        f->directory = !!(info.attributes & ATTR_DIRECTORY);
    }
    f->used = 1;
    f->generation = ++s->generation;
    s->files[n] = f;
    set32(s->chain_file, n);
    set32(s->chain_file + 4, f->generation);
    memcpy(s->chain_file + 8, s->chain_file, 8);

    put16(s, 89);
    put8(s, 0);                         /* no promises about other people */
    put8(s, 0);
    put32(s, action);
    put_times(s, &info);
    put64(s, info.allocated); put64(s, info.size);
    put32(s, info.attributes); put32(s, 0);
    put(s, s->chain_file, 16);
    put32(s, 0); put32(s, 0);
    return PS_OK;
}

static nts do_close(server *s, const request *r)
{
    const uint8_t *b = body(r, 24, 24);
    ps_info info;
    file *f;
    int want;

    if (!b)
        return PS_INVALID_PARAMETER;
    if (!(f = find_file(s, r, b + 8)))
        return PS_FILE_CLOSED;
    memset(&info, 0, sizeof(info));
    want = get16(b + 2) & 1 && f->handle &&
           !s->host->info(s->me, f->handle, &info);
    drop_file(s, get32(s->chain_file));
    put16(s, 60);
    put16(s, want);
    put32(s, 0);
    put_times(s, &info);
    put64(s, info.allocated); put64(s, info.size); put32(s, info.attributes);
    return PS_OK;
}

static nts do_read(server *s, const request *r)
{
    const uint8_t *b = body(r, 48, 49);
    uint32_t size, got = 0;
    size_t start = s->at;
    uint8_t *p;
    file *f;
    nts status;

    if (!b)
        return PS_INVALID_PARAMETER;
    if (!(f = find_file(s, r, b + 16)))
        return PS_FILE_CLOSED;
    size = get32(b + 4);
    if (size > IO_MAX || size > r->charge * 0x10000u ||
        get64(b + 8) > 0x7fffffffffffffffull - IO_MAX)
        return PS_INVALID_PARAMETER;
    if (!(f->access & (MAY_READ | MAY_EXECUTE)))
        return PS_ACCESS_DENIED;
    if (f->directory)
        return PS_INVALID_REQUEST;
    put16(s, 17);
    put8(s, HEAD + 16); put8(s, 0);
    put32(s, 0); put32(s, 0); put32(s, 0);
    if (!f->handle) {
        status = read_pipe(s, f, size, &got);
        if (status && status != PS_BUFFER_OVERFLOW)
            return status;
    } else {
        if (!(p = room(s, size)))
            return PS_NO_RESOURCES;
        got = size;
        status = s->host->read(s->me, f->handle, get64(b + 8), p, &got);
        if (status || got > size)
            return status ? status : PS_UNEXPECTED_IO;
        if ((!got && size) || got < get32(b + 32))
            return PS_END_OF_FILE;
        s->at = start + 16 + got;
    }
    if (!s->full)
        set32(s->out + start + 4, got);
    return status;
}

static nts do_write(server *s, const request *r)
{
    const uint8_t *b = body(r, 48, 49), *p;
    uint32_t size, done;
    uint64_t at;
    ps_info info;
    file *f;
    nts status;

    if (!b)
        return PS_INVALID_PARAMETER;
    if (!(f = find_file(s, r, b + 16)))
        return PS_FILE_CLOSED;
    size = done = get32(b + 4);
    at = get64(b + 8);
    if (size > IO_MAX || size > r->charge * 0x10000u ||
        !(p = slice(r, get16(b + 2), size)))
        return PS_INVALID_PARAMETER;
    if (!(f->access & (MAY_WRITE | MAY_APPEND)))
        return PS_ACCESS_DENIED;
    if (f->directory)
        return PS_INVALID_REQUEST;
    if (!f->handle) {
        if ((status = rpc(s, f, p, size)))
            return status;
    } else {
        if (at == ALL_ONES || !(f->access & MAY_WRITE)) {
            /* At the end. Who may only add has to begin there. */
            if ((status = s->host->info(s->me, f->handle, &info)))
                return status;
            if (at != ALL_ONES && at < info.size)
                return PS_ACCESS_DENIED;
            if (at == ALL_ONES)
                at = info.size;
        }
        if (at > 0x7fffffffffffffffull - IO_MAX)
            return PS_INVALID_PARAMETER;
        if ((status = s->host->write(s->me, f->handle, at, p, &done)))
            return status;
        if (get32(b + 44) & 1 && (status = s->host->flush(s->me, f->handle)))
            return status;
    }
    put16(s, 17); put16(s, 0);
    put32(s, done); put32(s, 0); put32(s, 0);
    return PS_OK;
}

static nts do_lock(server *s, const request *r)
{
    const uint8_t *b = body(r, 24, 48), *l;
    unsigned count, i;
    nts status = PS_OK;
    file *f;

    if (!b || !(count = get16(b + 2)) || count > 64 ||
        !(l = slice(r, HEAD + 24, count * 24)))
        return PS_INVALID_PARAMETER;
    if (!(f = find_file(s, r, b + 8)))
        return PS_FILE_CLOSED;
    if (!f->handle || f->directory)
        return PS_INVALID_REQUEST;
    if (!(f->access & (MAY_READ | MAY_WRITE)))
        return PS_ACCESS_DENIED;
    for (i = 0; i < count && !status; i++) {
        uint32_t flags = get32(l + i * 24 + 16);
        uint64_t at = get64(l + i * 24), size = get64(l + i * 24 + 8);
        if ((flags & 7) != 1 && (flags & 7) != 2 && (flags & 7) != 4)
            status = PS_INVALID_PARAMETER;
        else if (size && at + (size - 1) < at)
            status = 0xC00001A1u;       /* beyond the end of numbers */
        else
            status = s->host->lock(s->me, f->handle, at, size,
                                   !!(flags & 2), !!(flags & 4));
    }
    if (status) {
        /* All or nothing */
        for (i = i ? i - 1 : 0; i-- > 0;)
            if (get32(l + i * 24 + 16) & 3)
                s->host->lock(s->me, f->handle, get64(l + i * 24),
                              get64(l + i * 24 + 8), 0, 1);
        return status;
    }
    put16(s, 4); put16(s, 0);
    return PS_OK;
}

static nts do_ioctl(server *s, const request *r)
{
    const uint8_t *b = body(r, 56, 57), *in;
    uint32_t code, size, most, got = 0;
    size_t start = s->at;
    unsigned i;
    file *f;
    nts status = PS_OK;

    if (!b)
        return PS_INVALID_PARAMETER;
    code = get32(b + 4);
    size = get32(b + 28);
    most = get32(b + 44);
    in = size ? slice(r, get32(b + 24), size) : b;
    if (!in || most > IO_MAX)
        return PS_INVALID_PARAMETER;
    if (get32(b + 48) != 1)
        return PS_NOT_SUPPORTED;

    put16(s, 49); put16(s, 0);
    put32(s, code);
    put(s, b + 8, 16);
    put32(s, HEAD + 48); put32(s, 0);
    put32(s, HEAD + 48); put32(s, 0);
    put32(s, 0); put32(s, 0);

    if (code == 0x00140204) {
        /* Did somebody change the first words on the way? If they don't match
         * hang up without a word, as the rules say. */
        if (size < 24 || get16(in + 22) != s->dialect_count ||
            size < 24 + s->dialect_count * 2 || most < 24)
            goto cheat;
        for (i = 0; i < s->dialect_count; i++)
            if (get16(in + 24 + i * 2) != s->dialects[i])
                goto cheat;
        if (get32(in) != s->client_capabilities ||
            memcmp(in + 4, s->client_guid, 16) ||
            get16(in + 20) != s->client_mode)
            goto cheat;
        put32(s, s->said_capabilities);
        put(s, s->config->guid, 16);
        put16(s, 3); put16(s, s->dialect);
        got = 24;
    } else if (code == 0x0011c017 && r->tree->pipe) {
        if (!(f = find_file(s, r, b + 8)))
            return PS_FILE_CLOSED;
        if ((status = rpc(s, f, in, size)))
            return status;
        status = read_pipe(s, f, most, &got);
        if (status && status != PS_BUFFER_OVERFLOW)
            return status;
    } else {
        return code == 0x00060194 ? PS_NAME_NOT_FOUND : PS_INVALID_REQUEST;
    }
    if (!s->full)
        set32(s->out + start + 36, got);
    return status;
cheat:
    s->leave = 2;
    return PS_ACCESS_DENIED;
}

static int put_entry(server *s, unsigned kind, const ps_entry *e, size_t end)
{
    static const uint8_t fixed[] = { [1] = 64, [2] = 68, [3] = 94, [12] = 12,
                                     [37] = 104, [38] = 80 };
    size_t need = fixed[kind] + e->length * 2;
    const ps_info *i = &e->info;

    if (need > end - s->at)
        return 0;
    put32(s, 0); put32(s, 0);
    if (kind != 12) {
        put_times(s, i);
        put64(s, i->size); put64(s, i->allocated);
        put32(s, i->attributes);
    }
    put32(s, e->length * 2);
    if (kind != 12 && kind != 1)
        put32(s, 0);                    /* extended attributes */
    if (kind == 3 || kind == 37)
        room(s, 26);                    /* no short name */
    if (kind == 37)
        put16(s, 0);
    if (kind == 38)
        put32(s, 0);
    if (kind == 37 || kind == 38)
        put64(s, i->id);
    put_name(s, e->name, e->length);
    return 1;
}

static nts do_list(server *s, const request *r)
{
    const uint8_t *b = body(r, 32, 33), *p;
    unsigned kind, flags, n, i;
    size_t start, first, last = 0, end;
    uint32_t most;
    int restart;
    file *f;
    nts status = PS_OK;

    if (!b)
        return PS_INVALID_PARAMETER;
    if (!(f = find_file(s, r, b + 8)))
        return PS_FILE_CLOSED;
    kind = b[2]; flags = b[3];
    n = get16(b + 26) / 2;
    p = n ? slice(r, get16(b + 24), n * 2) : b;
    most = get32(b + 28);
    if (!p || n > 255 || most > IO_MAX || most > r->charge * 0x10000u)
        return PS_INVALID_PARAMETER;
    if (kind != 1 && kind != 2 && kind != 3 && kind != 12 && kind != 37 &&
        kind != 38)
        return PS_INVALID_CLASS;
    if (!f->handle || !f->directory)
        return PS_INVALID_PARAMETER;
    if (!(f->access & MAY_READ))
        return PS_ACCESS_DENIED;

    restart = flags & 0x11 || !f->listing;
    if (restart) {
        for (i = 0; i < n; i++)
            f->pattern[i] = get16(p + i * 2);
        if (!n)
            f->pattern[n++] = '*';
        f->pattern_length = n;
        f->kept = 0;
        f->listing = 1;
    }
    start = s->at;
    put16(s, 9); put16(s, HEAD + 8); put32(s, 0);
    first = s->at;
    if (s->full || most > s->out_room - s->at)
        return PS_NO_RESOURCES;
    end = s->at + most;
    for (;;) {
        size_t here;
        if (!f->kept) {
            status = s->host->list(s->me, f->handle, restart, &f->entry);
            restart = 0;
            if (status)
                break;
            if (f->entry.length > 255 ||
                !fits(f->pattern, f->pattern_length, f->entry.name,
                      f->entry.length))
                continue;
        }
        f->kept = 1;
        /* Each one begins on a multiple of 8 */
        here = first + ((s->at - first + 7) & ~(size_t)7);
        if (here > end)
            break;
        room(s, here - s->at);
        if (!put_entry(s, kind, &f->entry, end))
            break;
        if (last)
            set32(s->out + last, (uint32_t)(here - last));
        last = here;
        f->kept = 0;
        if (flags & 2)
            break;
    }
    if (!last) {
        if (status == PS_NO_MORE_FILES)
            return f->listing == 1 ? PS_NO_SUCH_FILE : PS_NO_MORE_FILES;
        return status ? status : PS_LENGTH_MISMATCH;
    }
    f->listing = 2;
    /* Room that was taken for one that didn't fit isn't part of it */
    set32(s->out + start + 4, (uint32_t)(s->at - first));
    return PS_OK;
}

static void put_all_info(server *s, unsigned kind, const file *f,
                         const ps_info *i)
{
    if (kind == 4 || kind == 18) {
        put_times(s, i);
        put32(s, i->attributes); put32(s, 0);
    }
    if (kind == 5 || kind == 18) {
        put64(s, i->allocated); put64(s, i->size);
        put32(s, i->links ? i->links : 1);
        put8(s, i->delete_pending); put8(s, f->directory); put16(s, 0);
    }
    if (kind == 6 || kind == 18)
        put64(s, i->id);
    if (kind == 7 || kind == 18)
        put32(s, 0);
    if (kind == 8 || kind == 18)
        put32(s, f->access);
    if (kind == 14 || kind == 18)
        put64(s, 0);
    if (kind == 16 || kind == 18)
        put32(s, 0);
    if (kind == 17 || kind == 18)
        put32(s, 0);
    if (kind == 9 || kind == 18) {
        put32(s, (f->length + 1) * 2);
        put16(s, '\\');
        put_name(s, f->name, f->length);
    }
}

static nts do_query(server *s, const request *r)
{
    const uint8_t *b = body(r, 40, 41);
    static const uint8_t anybody[44] = {
        1, 0, 0, 0x80, 20, 0, 0, 0, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0,
        1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0
    };
    static const uint16_t data[] = { ':', ':', '$', 'D', 'A', 'T', 'A' };
    static const uint16_t ntfs[] = { 'N', 'T', 'F', 'S' };
    unsigned kind, n;
    uint32_t most, size;
    uint64_t total, unused;
    size_t start = s->at, first;
    ps_info i;
    file *f;
    nts status;

    if (!b)
        return PS_INVALID_PARAMETER;
    if (!(f = find_file(s, r, b + 24)))
        return PS_FILE_CLOSED;
    kind = b[3];
    most = get32(b + 4);
    if (most > IO_MAX)
        return PS_INVALID_PARAMETER;
    memset(&i, 0, sizeof(i));
    if (f->handle && (status = s->host->info(s->me, f->handle, &i)))
        return status;
    put16(s, 9); put16(s, HEAD + 8); put32(s, 0);
    first = s->at;

    if (b[2] == 1) {
        if (!f->handle && kind != 5)
            return PS_INVALID_CLASS;
        if ((kind == 4 || kind == 18 || kind == 34) &&
            !(f->access & MAY_READ_INFO))
            return PS_ACCESS_DENIED;
        switch (kind) {
        case 4: case 5: case 6: case 7: case 8: case 9: case 14: case 16:
        case 17: case 18:
            put_all_info(s, kind, f, &i);
            break;
        case 15:
            return PS_NO_EAS;
        case 22:
            if (!f->directory) {
                put32(s, 0); put32(s, 14);
                put64(s, i.size); put64(s, i.allocated);
                put_name(s, data, 7);
            }
            break;
        case 28:
            put64(s, i.size); room(s, 8);
            break;
        case 34:
            put_times(s, &i);
            put64(s, i.allocated); put64(s, i.size);
            put32(s, i.attributes); put32(s, 0);
            break;
        case 35:
            put32(s, i.attributes); put32(s, 0);
            break;
        default:
            return kind == 48 ? PS_NOT_SUPPORTED : PS_INVALID_CLASS;
        }
    } else if (b[2] == 2) {
        if (!f->handle)
            return PS_INVALID_CLASS;
        total = unused = 0;
        if (kind == 3 || kind == 7) {
            status = s->host->space(s->me, r->tree->share.data, &total,
                                    &unused);
            if (status)
                return status;
        }
        switch (kind) {
        case 1:
            n = length16(r->tree->share.name);
            put64(s, 0);
            put32(s, 0x50415753);
            put32(s, n * 2);
            put16(s, 0);
            put_name(s, r->tree->share.name, n);
            break;
        case 3:
            put64(s, total / 4096); put64(s, unused / 4096);
            put32(s, 8); put32(s, 512);
            break;
        case 4:
            put32(s, 7); put32(s, 0x20 | (r->tree->share.read_only ? 2 : 0));
            break;
        case 5:
            put32(s, 0x7 | (r->tree->share.read_only ? 0x80000 : 0));
            put32(s, 255);
            put32(s, 8);
            put_name(s, ntfs, 4);
            break;
        case 7:
            put64(s, total / 4096);
            put64(s, unused / 4096); put64(s, unused / 4096);
            put32(s, 8); put32(s, 512);
            break;
        case 11:
            put32(s, 512); put32(s, 4096); put32(s, 4096); put32(s, 4096);
            put32(s, 3); put32(s, 0); put32(s, 0);
            break;
        default:
            return PS_INVALID_CLASS;
        }
    } else if (b[2] == 3) {
        put(s, anybody, sizeof(anybody));
        if (most < sizeof(anybody)) {
            /* The answer to this one says how much is needed */
            s->at = start;
            put16(s, 9); put16(s, 0); put32(s, 4);
            put32(s, sizeof(anybody));
            return PS_BUFFER_TOO_SMALL;
        }
    } else {
        return PS_NOT_SUPPORTED;
    }
    if (s->full)
        return PS_NO_RESOURCES;
    size = (uint32_t)(s->at - first);
    status = PS_OK;
    if (size > most) {
        /* Names may be cut, the rest not */
        int named = (b[2] == 1 && (kind == 9 || kind == 18 || kind == 22)) ||
                    (b[2] == 2 && (kind == 1 || kind == 5));
        if (!named || most < (b[2] == 1 && kind == 18 ? 100u : 24u))
            return PS_LENGTH_MISMATCH;
        size = most;
        s->at = first + most;
        status = PS_BUFFER_OVERFLOW;
    }
    set32(s->out + start + 4, size);
    return status;
}

static nts do_set(server *s, const request *r)
{
    const uint8_t *b = body(r, 32, 33), *p;
    uint16_t name[PS_NAME_MAX];
    unsigned kind, length;
    uint32_t size;
    ps_info i;
    file *f;
    nts status;

    if (!b)
        return PS_INVALID_PARAMETER;
    if (!(f = find_file(s, r, b + 16)))
        return PS_FILE_CLOSED;
    kind = b[3];
    size = get32(b + 4);
    if (!(p = slice(r, get16(b + 8), size)))
        return PS_INVALID_PARAMETER;
    if (b[2] != 1 || !f->handle)
        return PS_NOT_SUPPORTED;
    switch (kind) {
    case 4:
        if (!(f->access & MAY_WRITE_INFO))
            return PS_ACCESS_DENIED;
        if (size < 36)
            return PS_LENGTH_MISMATCH;
        memset(&i, 0, sizeof(i));
        /* -1 and -2 mean "don't touch the time while I write" */
        i.created = get64(p); i.accessed = get64(p + 8);
        i.written = get64(p + 16); i.changed = get64(p + 24);
        if (i.created >> 63) i.created = 0;
        if (i.accessed >> 63) i.accessed = 0;
        if (i.written >> 63) i.written = 0;
        if (i.changed >> 63) i.changed = 0;
        i.attributes = get32(p + 32) & 0x31a7u;
        status = s->host->set_basic(s->me, f->handle, &i);
        break;
    case 10:
        if (!(f->access & MAY_DELETE) || r->tree->share.read_only ||
            !f->length)
            return PS_ACCESS_DENIED;
        if (size < 20 || get32(p + 16) > size - 20)
            return PS_LENGTH_MISMATCH;
        if (get64(p + 8))
            return PS_INVALID_PARAMETER;
        length = get32(p + 16);
        p += 20;
        if (length >= 2 && get16(p) == '\\') {
            p += 2; length -= 2;
        }
        if ((status = read_path(p, length, name, &length)))
            return status;
        if (!length)
            return PS_NAME_INVALID;
        status = s->host->rename(s->me, f->handle, r->tree->share.data, name,
                                 length, !!slice(r, get16(b + 8), 1)[0]);
        if (!status) {
            memcpy(f->name, name, (length + 1) * 2);
            f->length = length;
        }
        break;
    case 13:
    case 64:
        if (!(f->access & MAY_DELETE) || r->tree->share.read_only ||
            !f->length)
            return PS_ACCESS_DENIED;
        if (size < (kind == 13 ? 1u : 4u))
            return PS_LENGTH_MISMATCH;
        status = s->host->set_delete(s->me, f->handle, p[0] & 1);
        break;
    case 19:
    case 20:
        if (!(f->access & MAY_WRITE))
            return PS_ACCESS_DENIED;
        if (size < 8)
            return PS_LENGTH_MISMATCH;
        if (f->directory || get64(p) >> 63)
            return PS_INVALID_PARAMETER;
        if (kind == 19) {
            /* "Keep this much ready": only matters if that cuts something */
            if ((status = s->host->info(s->me, f->handle, &i)))
                return status;
            if (get64(p) >= i.size)
                break;
        }
        status = s->host->set_size(s->me, f->handle, get64(p));
        break;
    case 14:
    case 16:
        status = PS_OK;
        break;
    default:
        return PS_NOT_SUPPORTED;
    }
    if (!status)
        put16(s, 2);
    return status;
}

/* ---- one message ---- */

/* Every number once, and not too far ahead. So nobody can record a message and
 * send it again. */
static int new_number(server *s, uint64_t id, unsigned charge)
{
    unsigned i;

    if (id < s->lowest || id - s->lowest > WINDOW - CREDITS_MAX)
        return 0;
    for (i = 0; i < charge; i++) {
        unsigned bit = (unsigned)((id + i) % WINDOW);
        if (s->seen[bit / 8] >> (bit % 8) & 1)
            return 0;
        s->seen[bit / 8] |= (uint8_t)(1 << (bit % 8));
    }
    for (;;) {
        unsigned bit = (unsigned)(s->lowest % WINDOW);
        if (!(s->seen[bit / 8] >> (bit % 8) & 1))
            return 1;
        s->seen[bit / 8] &= (uint8_t)~(1 << (bit % 8));
        s->lowest++;
    }
}

static nts run(server *s, request *r, uint32_t *tree_id)
{
    const uint8_t *b;
    unsigned n;

    switch (r->command) {
    case NEGOTIATE:
        return do_negotiate(s, r);
    case SESSION_SETUP:
        return do_login(s, r);
    case ECHO:
        put16(s, 4); put16(s, 0);
        return s->step == 2 ? PS_OK : PS_ACCESS_DENIED;
    }
    if (s->step != 2 || r->session != s->session)
        return PS_NO_SUCH_SESSION;
    switch (r->command) {
    case LOGOFF:
        s->leave = 1;
        put16(s, 4); put16(s, 0);
        return PS_OK;
    case TREE_CONNECT:
        return do_tree(s, r, tree_id);
    }
    n = r->tree_id - 1;
    if (n >= TREES_MAX || !s->trees[n].used)
        return PS_NETWORK_NAME_GONE;
    r->tree = &s->trees[n];
    switch (r->command) {
    case TREE_DISCONNECT:
        drop_tree(s, n);
        put16(s, 4); put16(s, 0);
        return PS_OK;
    case CREATE:
        return do_create(s, r);
    case CLOSE:
        return do_close(s, r);
    case FLUSH: {
        file *f;
        nts status;
        if (!(b = body(r, 24, 24)))
            return PS_INVALID_PARAMETER;
        if (!(f = find_file(s, r, b + 8)))
            return PS_FILE_CLOSED;
        if (f->handle && !f->directory &&
            f->access & (MAY_WRITE | MAY_APPEND) &&
            (status = s->host->flush(s->me, f->handle)))
            return status;
        put16(s, 4); put16(s, 0);
        return PS_OK;
    }
    case READ:
        return do_read(s, r);
    case WRITE:
        return do_write(s, r);
    case LOCK:
        return do_lock(s, r);
    case IOCTL:
        return do_ioctl(s, r);
    case QUERY_DIRECTORY:
        return do_list(s, r);
    case QUERY_INFO:
        return do_query(s, r);
    case SET_INFO:
        return do_set(s, r);
    case CHANGE_NOTIFY:
        return PS_NOT_SUPPORTED;
    }
    return PS_INVALID_PARAMETER;
}

/* A string of requests. The answers go into s->out from s->at on.
 * -1: hang up. */
static int message(server *s, const uint8_t *p, size_t size)
{
    size_t last = 0, start, base = s->at;
    int first = 1;

    s->chain_status = PS_OK;
    memset(s->chain_file, 0xff, 16);
    for (;; first = 0) {
        uint32_t next, tree_id;
        request r;
        uint8_t *h;
        nts status;
        int grant, related;

        if (size < HEAD + 2 || memcmp(p, "\xfeSMB", 4) || get16(p + 4) != 64)
            return -1;
        next = get32(p + 20);
        if (next && (next & 7 || next < HEAD + 2 || next > size))
            return -1;
        memset(&r, 0, sizeof(r));
        r.p = p;
        r.size = next ? next : (uint32_t)size;
        r.charge = get16(p + 6) ? get16(p + 6) : 1;
        r.command = get16(p + 12);
        r.asked = get16(p + 14);
        r.flags = get32(p + 16);
        r.id = get64(p + 24);
        r.tree_id = get32(p + 36);
        r.session = get64(p + 40);
#ifdef PS_FUZZ
        if (s->fuzz) {
            r.session = s->session;
            r.id = s->lowest;
        }
#endif
        if (r.flags & 1)
            return -1;                  /* an answer? We didn't ask */
        related = r.flags & 4 && !first;
        if (related) {
            r.session = s->chain_session;
            r.tree_id = s->chain_tree;
        } else {
            memset(s->chain_file, 0xff, 16);
            s->chain_status = PS_OK;
        }
        s->chain_session = r.session;
        s->chain_tree = tree_id = r.tree_id;

        if (r.command == CANCEL) {
            /* Everything is answered at once, so there's nothing to cancel */
            if (!next)
                return 0;
            p += next; size -= next;
            continue;
        }
        if (r.charge > CREDITS_MAX || (int)r.charge > s->credits ||
            !new_number(s, r.id, r.charge))
            return -1;
        s->credits -= r.charge;

        /* Each one begins on a multiple of 8 */
        start = base + ((s->at - base + 7) & ~(size_t)7);
        if (last) {
            room(s, start - s->at);
            if (!s->full)
                set32(s->out + last + 20, (uint32_t)(start - last));
        }
        start = s->at;
        h = room(s, HEAD);
        if (!h)
            return -1;
        /* What fails takes along what hangs on it */
        if (related && s->chain_status && r.command != CREATE &&
            r.command != TREE_CONNECT)
            status = s->chain_status;
        else
            status = run(s, &r, &tree_id);
        if (s->full) {
            status = PS_NO_RESOURCES;
            s->full = 0;
        }
        if (status && status != PS_MORE_PROCESSING &&
            status != PS_BUFFER_OVERFLOW && status != PS_BUFFER_TOO_SMALL) {
            s->at = start + HEAD;
            put16(s, 9); put16(s, 0); put32(s, 0); put8(s, 0);
            if (s->full)
                return -1;
            s->chain_status = status;
        } else if (status != PS_BUFFER_TOO_SMALL) {
            s->chain_status = PS_OK;
        }
        if (s->leave == 2)
            return -1;

        grant = r.asked < 1 ? 1 : (int)r.asked;
        if (grant > CREDITS_MAX - s->credits)
            grant = CREDITS_MAX - s->credits;
        if (s->step < 2 && grant > 8)
            grant = 8;
        s->credits += grant;

        h = s->out + start;
        memcpy(h, "\xfeSMB", 4);
        set16(h + 4, 64);
        set16(h + 6, r.charge);
        set32(h + 8, status);
        set16(h + 12, r.command);
        set16(h + 14, (unsigned)grant);
        set32(h + 16, 1 | (related ? 4 : 0));
        set64(h + 24, r.id);
        set32(h + 36, tree_id);
        set64(h + 40, r.command == NEGOTIATE ? 0 :
                      r.command == SESSION_SETUP ? s->session : r.session);
        last = start;

        if (r.command == NEGOTIATE && !status) {
            ps_hash_more(s->hash, r.p, r.size);
            ps_hash_more(s->hash, h, s->at - start);
        } else if (r.command == SESSION_SETUP) {
            if (status == PS_MORE_PROCESSING)
                ps_hash_more(s->login_hash, h, s->at - start);
            if (!status) {
                set32(h + 16, 9);       /* this one is signed */
                ps_cmac(s->key_sign, h, s->at - start, h + 48);
                s->step = 2;
            }
        }
        /* Nothing before signing in may hang together */
        if (!next || r.command == NEGOTIATE || r.command == SESSION_SETUP)
            return 0;
        p += next; size -= next;
    }
}

/* ---- the connection ---- */

/* An old greeting. Say that we speak SMB 2 and up, they then ask again. */
static int old_hello(server *s, const uint8_t *p, size_t size)
{
    static const char wild[] = "\2SMB 2.???";
    size_t i;
    uint8_t *h;

    if (s->step || s->lowest || size < 40 || p[4] != 0x72)
        return -1;
    for (i = 35; i + sizeof(wild) <= size; i++)
        if (!memcmp(p + i, wild, sizeof(wild)))
            break;
    if (i + sizeof(wild) > size)
        return -1;
    new_number(s, 0, 1);
    if (!(h = room(s, HEAD)))
        return -1;
    memcpy(h, "\xfeSMB", 4);
    set16(h + 4, 64);
    set16(h + 14, 1);
    set32(h + 16, 1);
    put16(s, 65); put16(s, 3); put16(s, 0x2ff); put16(s, 0);
    put(s, s->config->guid, 16);
    put32(s, 0);
    put32(s, 0x10000); put32(s, 0x10000); put32(s, 0x10000);
    put64(s, s->host->now(s->me)); put64(s, 0);
    put16(s, HEAD + 64); put16(s, sizeof(ps_first_token));
    put32(s, 0);
    put(s, ps_first_token, sizeof(ps_first_token));
    return 0;
}

#ifdef PS_FUZZ
void (*ps_heard)(const uint8_t *p, size_t size);
#endif

#define LETTER 52       /* the envelope of an encrypted message */

/* 0: answer is ready from s->out + 4 to s->at. -1: hang up. */
static int one(server *s, uint8_t *p, size_t size)
{
    uint8_t *t = s->out + 4;

    s->full = 0;
    s->at = 4;
    if (size < 4)
        return -1;
    if (s->step < 2) {
        if (!memcmp(p, "\xffSMB", 4))
            return old_hello(s, p, size);
        return message(s, p, size);
    }
    if (s->fuzz)
        return message(s, p, size);
    if (size < LETTER + HEAD || memcmp(p, "\xfdSMB", 4) ||
        get32(p + 36) != size - LETTER || get16(p + 42) != 1 ||
        get64(p + 44) != s->session ||
        aes128ccm_decrypt(s->key_in, p + 20, 11, p + 20, 32, p + LETTER,
                          size - LETTER, p + 4, 16))
        return -1;
#ifdef PS_FUZZ
    if (ps_heard)
        ps_heard(p + LETTER, size - LETTER);
#endif
    s->at = 4 + LETTER;
    if (message(s, p + LETTER, size - LETTER))
        return -1;
    if (s->at == 4 + LETTER)
        return 0;
    memset(t, 0, LETTER);
    memcpy(t, "\xfdSMB", 4);
    set64(t + 20, ++s->nonce);
    set32(t + 36, (uint32_t)(s->at - 4 - LETTER));
    set16(t + 42, 1);
    set64(t + 44, s->session);
    aes128ccm_encrypt(s->key_out, t + 20, 11, t + 20, 32, t + LETTER,
                      s->at - 4 - LETTER, t + 4, 16);
    return 0;
}

static int more_room(server *s, size_t in, size_t out)
{
    uint8_t *a = malloc(in), *b = malloc(out);

    if (!a || !b) {
        free(a); free(b);
        return -1;
    }
    free(s->in); free(s->out);
    s->in = a; s->in_room = in;
    s->out = b; s->out_room = out;
    return 0;
}

static void serve(const ps_config *config, void *me, int fuzz)
{
    server *s = calloc(1, sizeof(*s));
    uint8_t head[4];
    size_t size;
    unsigned n;

    if (!s)
        return;
    s->config = config;
    s->host = config->host;
    s->me = me;
    s->credits = 1;
    if (more_room(s, FRAME_FIRST, FRAME_FIRST))
        goto done;
    if (fuzz) {
        s->fuzz = 1;
        s->step = 2;
        s->session = 1;
        s->credits = CREDITS_MAX;
        s->dialect = 0x311;
    }
    while (!s->leave) {
        if (s->step == 2 && s->in_room != FRAME_MAX &&
            more_room(s, FRAME_MAX, ANSWER_MAX))
            break;
        if (s->host->receive(me, head, 4))
            break;
        size = (size_t)head[1] << 16 | (size_t)head[2] << 8 | head[3];
        if (head[0] == 0x85 && !size)
            continue;                   /* "still there" */
        if (head[0] || size > s->in_room ||
            s->host->receive(me, s->in, size) || one(s, s->in, size))
            break;
        if (s->at <= 4)
            continue;
        size = s->at - 4;
        s->out[0] = 0;
        s->out[1] = (uint8_t)(size >> 16);
        s->out[2] = (uint8_t)(size >> 8);
        s->out[3] = (uint8_t)size;
        if (s->step == 2 && !fuzz && size == LETTER)
            continue;
        if (s->host->send(me, s->out, s->at))
            break;
    }
done:
    for (n = 0; n < FILES_MAX; n++)
        drop_file(s, n);
    free(s->in);
    free(s->out);
    ps_wipe(s, sizeof(*s));
    free(s);
}

void ps_serve(const ps_config *config, void *me)
{
    serve(config, me, 0);
}

#ifdef PS_FUZZ
void ps_serve_inside(const ps_config *config, void *me)
{
    serve(config, me, 1);
}
#endif
