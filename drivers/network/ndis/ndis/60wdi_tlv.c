/*
 * PROJECT:     PawOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI: writing and reading the messages
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Behind the header a message is a list of entries: two bytes type, two bytes
 * length, then the contents, which can be such a list again. Nothing is
 * aligned.
 */

#include "ndis6_wdi.h"

#define TLV_HEADER 4

VOID
WdiWriterInit(
    _Out_ PWDI_WRITER Writer)
{
    RtlZeroMemory(Writer, sizeof(*Writer));
    Writer->Size = 1024;
    Writer->Buffer = ExAllocatePoolWithTag(NonPagedPool, Writer->Size, NDIS6_WDI_TAG);
    if (Writer->Buffer == NULL)
    {
        Writer->Failed = TRUE;
        return;
    }
    RtlZeroMemory(Writer->Buffer, sizeof(WDI_MESSAGE_HEADER));
    Writer->Length = sizeof(WDI_MESSAGE_HEADER);
}

VOID
WdiWriterFree(
    _Inout_ PWDI_WRITER Writer)
{
    if (Writer->Buffer != NULL)
        ExFreePoolWithTag(Writer->Buffer, NDIS6_WDI_TAG);
    Writer->Buffer = NULL;
}

static
PUCHAR
WdiReserve(
    _Inout_ PWDI_WRITER Writer,
    _In_ ULONG Length)
{
    PUCHAR Place;

    if (Writer->Failed)
        return NULL;

    if (Length > Writer->Size - Writer->Length)
    {
        ULONG Size = (Writer->Length + Length) * 2;
        PUCHAR Buffer = ExAllocatePoolWithTag(NonPagedPool, Size, NDIS6_WDI_TAG);

        if (Buffer == NULL)
        {
            Writer->Failed = TRUE;
            return NULL;
        }
        RtlCopyMemory(Buffer, Writer->Buffer, Writer->Length);
        ExFreePoolWithTag(Writer->Buffer, NDIS6_WDI_TAG);
        Writer->Buffer = Buffer;
        Writer->Size = Size;
    }

    Place = Writer->Buffer + Writer->Length;
    Writer->Length += Length;
    return Place;
}

VOID
WdiPut(
    _Inout_ PWDI_WRITER Writer,
    _In_ USHORT Type,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PUCHAR Place;

    if (Length > MAXUSHORT)
    {
        Writer->Failed = TRUE;
        return;
    }
    Place = WdiReserve(Writer, TLV_HEADER + Length);
    if (Place == NULL)
        return;

    Place[0] = (UCHAR)Type;
    Place[1] = (UCHAR)(Type >> 8);
    Place[2] = (UCHAR)Length;
    Place[3] = (UCHAR)(Length >> 8);
    if (Length != 0)
        RtlCopyMemory(Place + TLV_HEADER, Data, Length);
}

VOID
WdiPutU8(
    _Inout_ PWDI_WRITER Writer,
    _In_ USHORT Type,
    _In_ UCHAR Value)
{
    WdiPut(Writer, Type, &Value, sizeof(Value));
}

VOID
WdiPutU32(
    _Inout_ PWDI_WRITER Writer,
    _In_ USHORT Type,
    _In_ ULONG Value)
{
    WdiPut(Writer, Type, &Value, sizeof(Value));
}

/* Starts an entry that holds other entries; WdiCloseTlv fills in its length */
ULONG
WdiOpenTlv(
    _Inout_ PWDI_WRITER Writer,
    _In_ USHORT Type)
{
    ULONG Mark = Writer->Length;

    WdiPut(Writer, Type, NULL, 0);
    return Mark;
}

VOID
WdiCloseTlv(
    _Inout_ PWDI_WRITER Writer,
    _In_ ULONG Mark)
{
    ULONG Length;

    if (Writer->Failed)
        return;

    Length = Writer->Length - Mark - TLV_HEADER;
    if (Length > MAXUSHORT)
    {
        Writer->Failed = TRUE;
        return;
    }
    Writer->Buffer[Mark + 2] = (UCHAR)Length;
    Writer->Buffer[Mark + 3] = (UCHAR)(Length >> 8);
}

VOID
WdiReaderInit(
    _Out_ PWDI_READER Reader,
    _In_opt_ const VOID *Data,
    _In_ ULONG Length)
{
    Reader->Cursor = Data;
    Reader->End = (Data != NULL) ? (const UCHAR *)Data + Length : NULL;
}

/* An entry that claims to be longer than what's left ends the list */
BOOLEAN
WdiNextTlv(
    _Inout_ PWDI_READER Reader,
    _Out_ PWDI_TLV Tlv)
{
    if (Reader->Cursor == NULL || Reader->End - Reader->Cursor < TLV_HEADER)
        return FALSE;

    Tlv->Type = WdiU16(Reader->Cursor);
    Tlv->Length = WdiU16(Reader->Cursor + 2);
    Tlv->Data = Reader->Cursor + TLV_HEADER;
    if ((ULONG_PTR)(Reader->End - Tlv->Data) < Tlv->Length)
        return FALSE;

    Reader->Cursor = Tlv->Data + Tlv->Length;
    return TRUE;
}

BOOLEAN
WdiFindTlv(
    _In_opt_ const VOID *Data,
    _In_ ULONG Length,
    _In_ USHORT Type,
    _Out_ PWDI_TLV Tlv)
{
    WDI_READER Reader;

    WdiReaderInit(&Reader, Data, Length);
    while (WdiNextTlv(&Reader, Tlv))
    {
        if (Tlv->Type == Type)
            return TRUE;
    }
    RtlZeroMemory(Tlv, sizeof(*Tlv));
    return FALSE;
}
