/*
 * PROJECT:     PawOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Capturing data for console calls, also from 32-bit programs on 64-bit PawOS
 */

#pragma once

/*
 * The pointers in the console messages are as wide as the server's, also in a 32-bit
 * program, so data can be captured for them directly. The narrow variants of csr.h
 * noted down the place of a temporary variable, and the server refused the call:
 * lines over 80 bytes came out empty, consoles couldn't be allocated or read.
 */
#undef CsrAllocateMessagePointer
#undef CsrCaptureMessageBuffer
#define CsrAllocateMessagePointer(Buffer, Length, Data) \
    CsrAllocateMessagePointerNative(Buffer, Length, (LPC_PVOID*)(Data))
#define CsrCaptureMessageBuffer(Buffer, Source, Length, Data) \
    CsrCaptureMessageBufferNative(Buffer, Source, Length, (LPC_PVOID*)(Data))
