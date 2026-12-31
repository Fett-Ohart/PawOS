/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Hashes, and files out of a pack
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pu.h"
#include <stdlib.h>
#include <string.h>
#include "mbedtls/sha256.h"
#define ZSTD_STATIC_LINKING_ONLY
#include "zstd.h"

struct PU_HASHER { mbedtls_sha256_context Context; };

PU_HASHER *pu_hash_begin(void)
{
    PU_HASHER *hasher = malloc(sizeof(*hasher));
    if (hasher)
    {
        mbedtls_sha256_init(&hasher->Context);
        mbedtls_sha256_starts_ret(&hasher->Context, 0);
    }
    return hasher;
}

void pu_hash_add(PU_HASHER *hasher, const void *data, size_t size)
{
    mbedtls_sha256_update_ret(&hasher->Context, data, size);
}

void pu_hash_end(PU_HASHER *hasher, PU_SHA *sha)
{
    if (!hasher)
        return;
    if (sha)
        mbedtls_sha256_finish_ret(&hasher->Context, sha->b);
    mbedtls_sha256_free(&hasher->Context);
    free(hasher);
}

void pu_hash(const void *data, size_t size, PU_SHA *sha)
{
    mbedtls_sha256_ret(data, size, sha->b, 0);
}

struct PU_UNPACK
{
    ZSTD_DStream *Stream;
    PU_HASHER *Hasher;
    PU_WRITE Write;
    void *Context;
    uint64_t Left;
    int Ended;
    uint8_t Out[65536];
};

static void *Alloc(void *opaque, size_t size) { (void)opaque; return malloc(size); }
static void Free(void *opaque, void *memory) { (void)opaque; free(memory); }

PU_UNPACK *pu_unpack_begin(uint64_t size, PU_WRITE write, void *context)
{
    ZSTD_customMem memory = { Alloc, Free, NULL };
    PU_UNPACK *unpack = calloc(1, sizeof(*unpack));
    if (!unpack)
        return NULL;
    unpack->Stream = ZSTD_createDStream_advanced(memory);
    unpack->Hasher = pu_hash_begin();
    unpack->Write = write;
    unpack->Context = context;
    unpack->Left = size;
    if (!unpack->Stream || !unpack->Hasher)
    {
        pu_unpack_end(unpack, NULL);
        return NULL;
    }
    ZSTD_initDStream(unpack->Stream);
    return unpack;
}

PU_STATUS pu_unpack_add(PU_UNPACK *unpack, const void *data, size_t size)
{
    ZSTD_inBuffer in = { data, size, 0 };
    for (;;)
    {
        ZSTD_outBuffer out = { unpack->Out, sizeof(unpack->Out), 0 };
        size_t result;
        if (unpack->Ended)
            return in.pos == in.size ? PU_OK : PU_DAMAGED;
        result = ZSTD_decompressStream(unpack->Stream, &out, &in);
        /* never more than the signed list says, whatever is in the pack */
        if (ZSTD_isError(result) || out.pos > unpack->Left)
            return PU_DAMAGED;
        unpack->Left -= out.pos;
        pu_hash_add(unpack->Hasher, unpack->Out, out.pos);
        if (out.pos && !unpack->Write(unpack->Context, unpack->Out, out.pos))
            return PU_NOMEM;
        if (!result)
            unpack->Ended = 1;
        else if (in.pos == in.size && out.pos < out.size)
            return PU_OK;
    }
}

PU_STATUS pu_unpack_end(PU_UNPACK *unpack, PU_SHA *sha)
{
    PU_STATUS status = unpack->Ended && !unpack->Left ? PU_OK : PU_DAMAGED;
    pu_hash_end(unpack->Hasher, sha);
    if (unpack->Stream)
        ZSTD_freeDStream(unpack->Stream);
    free(unpack);
    return status;
}
