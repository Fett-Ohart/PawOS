/*
 * PROJECT:     FreeLoader
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Zstandard decompression for compressed Btrfs files
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

ULONG
FrLdrZstdDecompress(
    _Out_writes_bytes_(OutLength) PVOID Out,
    _In_ ULONG OutLength,
    _In_reads_bytes_(InLength) const VOID* In,
    _In_ ULONG InLength);
