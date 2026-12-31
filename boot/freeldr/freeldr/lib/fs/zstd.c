/*
 * PROJECT:     FreeLoader
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Zstandard decompression for compressed Btrfs files
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <freeldr.h>
#include "fs/zstd.h"

/*
 * Built from the unmodified zstd sources of the Btrfs driver, as one unit and without the
 * parts that only make it faster: a BIOS loads us below 640 KB.
 */
#define HUF_FORCE_DECOMPRESS_X1
#define ZSTD_FORCE_DECOMPRESS_SEQUENCES_SHORT
#define ZSTD_NO_INLINE
#define ZSTD_STRIP_ERROR_STRINGS
#define ZSTD_LEGACY_SUPPORT 0
#define DYNAMIC_BMI2 0
#define XXH_STATIC_LINKING_ONLY

#include "../../../../../drivers/filesystems/btrfs/zstd/entropy_common.c"
#include "../../../../../drivers/filesystems/btrfs/zstd/error_private.c"
#include "../../../../../drivers/filesystems/btrfs/zstd/fse_decompress.c"
#include "../../../../../drivers/filesystems/btrfs/zstd/huf_decompress.c"
#include "../../../../../drivers/filesystems/btrfs/zstd/zstd_common.c"
#include "../../../../../drivers/filesystems/btrfs/zstd/zstd_ddict.c"
#include "../../../../../drivers/filesystems/btrfs/zstd/zstd_decompress.c"
#include "../../../../../drivers/filesystems/btrfs/zstd/zstd_decompress_block.c"
#include "../../../../../drivers/filesystems/btrfs/xxhash.c"

#define TAG_ZSTD 'dtsZ'

/**
 * @brief Decompresses the zstd frame at the start of a buffer. Whatever follows it is ignored,
 * as Btrfs pads its extents to whole sectors.
 *
 * @return The number of bytes produced, or 0 on failure.
 */
ULONG
FrLdrZstdDecompress(
    _Out_writes_bytes_(OutLength) PVOID Out,
    _In_ ULONG OutLength,
    _In_reads_bytes_(InLength) const VOID* In,
    _In_ ULONG InLength)
{
    SIZE_T FrameSize, Result;
    SIZE_T WorkspaceSize = ZSTD_estimateDCtxSize();
    ZSTD_DCtx* Context;
    PVOID Workspace;

    FrameSize = ZSTD_findFrameCompressedSize(In, InLength);
    if (ZSTD_isError(FrameSize))
        return 0;

    Workspace = FrLdrTempAlloc(WorkspaceSize, TAG_ZSTD);
    if (!Workspace)
        return 0;

    Context = ZSTD_initStaticDCtx(Workspace, WorkspaceSize);
    Result = Context ? ZSTD_decompressDCtx(Context, Out, OutLength, In, FrameSize) : 0;

    FrLdrTempFree(Workspace, TAG_ZSTD);

    return ZSTD_isError(Result) ? 0 : (ULONG)Result;
}
