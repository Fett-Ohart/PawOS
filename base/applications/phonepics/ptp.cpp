/*
 * PROJECT:     PawOS Phone Photos
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Talking to phones and cameras: PTP, which MTP builds on
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Every number that comes from the phone is checked: a broken or nasty one must not be able to do more than show nothing.
 */

#include "precomp.h"

#define BUFFER_SIZE     (256 * 1024)
#define ANSWER_MS       20000       /* a phone with many thousands of pictures thinks for a while */
#define MAX_LIST        (4 * 1024 * 1024)
#define MAX_THUMB       (4 * 1024 * 1024)

#define TYPE_COMMAND    1
#define TYPE_DATA       2
#define TYPE_RESPONSE   3

#include <pshpack1.h>
struct CONTAINER
{
    DWORD Length;
    WORD Type;
    WORD Code;
    DWORD Transaction;
    DWORD Params[5];
};
#include <poppack.h>

#define HEADER_SIZE 12

/* Walks through what the phone sent and stops at the end, whatever the phone claims */
class CReader
{
public:
    CReader(const BYTE *Data, DWORD Length) : Bad(FALSE), m_Data(Data), m_Left(Length) { }

    BOOL Bad;

    DWORD Number(INT Bytes)
    {
        DWORD Value = 0;
        if (m_Left < (DWORD)Bytes)
        {
            Bad = TRUE;
            m_Left = 0;
            return 0;
        }
        for (INT i = 0; i < Bytes; i++)
            Value |= (DWORD)m_Data[i] << (8 * i);
        Skip(Bytes);
        return Value;
    }

    void Skip(DWORD Bytes)
    {
        if (Bytes > m_Left)
        {
            Bad = TRUE;
            Bytes = m_Left;
        }
        m_Data += Bytes;
        m_Left -= Bytes;
    }

    void Text(LPWSTR Out, DWORD Max)
    {
        DWORD Count = Number(1), Done = 0;
        for (DWORD i = 0; i < Count && !Bad; i++)
        {
            WCHAR c = (WCHAR)Number(2);
            if (c && Done + 1 < Max)
                Out[Done++] = c;
        }
        Out[Done] = 0;
    }

    /* A list of WORDs. Is Wanted in it? */
    BOOL WordsHave(WORD Wanted, WORD Other, BOOL *HasOther)
    {
        BOOL Found = FALSE;
        for (DWORD Count = Number(4); Count && !Bad; Count--)
        {
            WORD Value = (WORD)Number(2);
            Found |= Value == Wanted;
            if (HasOther)
                *HasOther |= Value == Other;
        }
        return Found;
    }

private:
    const BYTE *m_Data;
    DWORD m_Left;
};

CPtp::CPtp()
{
    ZeroMemory(this, sizeof(*this));
    m_File = INVALID_HANDLE_VALUE;
}

void CPtp::Close()
{
    if (m_Usb)
    {
        if (!m_Broken)
            Command(0x1003, 0, NULL, NULL, NULL);       /* CloseSession */
        WinUsb_Free(m_Usb);
    }
    if (m_File != INVALID_HANDLE_VALUE)
        CloseHandle(m_File);
    free(m_Buffer);
    m_Buffer = NULL;
    m_Usb = NULL;
    m_File = INVALID_HANDLE_VALUE;
    m_Broken = FALSE;
}

BOOL CPtp::Open(LPCWSTR Path)
{
    USB_INTERFACE_DESCRIPTOR Desc;
    WINUSB_PIPE_INFORMATION Pipe;
    ULONG Wait = ANSWER_MS;
    DWORD Session = 1;
    WORD Code;

    Close();
    Name[0] = Serial[0] = 0;
    HasThumbs = HasPartial = FALSE;
    m_In = m_Out = 0;
    m_Transaction = 0;

    m_Buffer = (BYTE *)malloc(BUFFER_SIZE);
    m_File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                         FILE_FLAG_OVERLAPPED, NULL);
    if (!m_Buffer || m_File == INVALID_HANDLE_VALUE || !WinUsb_Initialize(m_File, &m_Usb))
    {
        m_Usb = NULL;
        Close();
        return FALSE;
    }

    if (!WinUsb_QueryInterfaceSettings(m_Usb, 0, &Desc))
        goto Fail;
    m_Interface = Desc.bInterfaceNumber;
    for (UCHAR i = 0; i < Desc.bNumEndpoints; i++)
    {
        if (!WinUsb_QueryPipe(m_Usb, 0, i, &Pipe) || Pipe.PipeType != UsbdPipeTypeBulk)
            continue;
        if (Pipe.PipeId & 0x80)
        {
            m_In = Pipe.PipeId;
            m_Packet = Pipe.MaximumPacketSize;
        }
        else
            m_Out = Pipe.PipeId;
    }
    if (!m_In || !m_Out || !m_Packet || m_Packet > 1024 || BUFFER_SIZE % m_Packet)
        goto Fail;
    WinUsb_SetPipePolicy(m_Usb, m_In, PIPE_TRANSFER_TIMEOUT, sizeof(Wait), &Wait);
    WinUsb_SetPipePolicy(m_Usb, m_Out, PIPE_TRANSFER_TIMEOUT, sizeof(Wait), &Wait);

    Code = Command(0x1002, 1, &Session, NULL, NULL);    /* OpenSession */
    if (Code == PTP_BROKEN)
    {
        /* Somebody stopped in the middle of a sentence. Start over: DeviceReset of the still image class */
        WINUSB_SETUP_PACKET Setup = { 0x21, 0x66, 0, m_Interface, 0 };
        ULONG Done;

        m_Broken = FALSE;
        WinUsb_ControlTransfer(m_Usb, Setup, NULL, 0, &Done, NULL);
        WinUsb_ResetPipe(m_Usb, m_In);
        WinUsb_ResetPipe(m_Usb, m_Out);
        m_Transaction = 0;
        Code = Command(0x1002, 1, &Session, NULL, NULL);
    }
    if (Code != PTP_OK && Code != PTP_SESSION_ALREADY_OPEN)
        goto Fail;
    m_Transaction = max(m_Transaction, 1);
    ReadDeviceInfo();
    if (!m_Broken)
        return TRUE;

Fail:
    m_Broken = TRUE;
    Close();
    return FALSE;
}

BOOL CPtp::Read(BYTE *Data, DWORD Length, DWORD *Done)
{
    ULONG Got = 0;

    if (!WinUsb_ReadPipe(m_Usb, m_In, Data, Length, &Got, NULL) || Got > Length)
    {
        m_Broken = TRUE;
        return FALSE;
    }
    *Done = Got;
    return TRUE;
}

/* The person pressed Stop in the middle of a long video. The class has a request for that; afterwards the pipe is empty
 * and the phone says when it is ready again. */
BOOL CPtp::Cancel(DWORD Transaction)
{
    WINUSB_SETUP_PACKET Setup = { 0x21, 0x64, 0, m_Interface, 6 };
    BYTE Data[6] = { 0x01, 0x40, (BYTE)Transaction, (BYTE)(Transaction >> 8), (BYTE)(Transaction >> 16),
                     (BYTE)(Transaction >> 24) };
    ULONG Done, Short = 300, Normal = ANSWER_MS;
    BOOL Ready = FALSE;

    if (WinUsb_ControlTransfer(m_Usb, Setup, Data, sizeof(Data), &Done, NULL))
    {
        /* What was already on its way */
        WinUsb_SetPipePolicy(m_Usb, m_In, PIPE_TRANSFER_TIMEOUT, sizeof(Short), &Short);
        for (INT i = 0; i < 400 && WinUsb_ReadPipe(m_Usb, m_In, m_Buffer, BUFFER_SIZE, &Done, NULL); i++)
            ;
        WinUsb_SetPipePolicy(m_Usb, m_In, PIPE_TRANSFER_TIMEOUT, sizeof(Normal), &Normal);
        for (INT i = 0; i < 20 && !Ready; i++)
        {
            WINUSB_SETUP_PACKET Ask = { 0xA1, 0x67, 0, m_Interface, 32 };
            BYTE Status[32] = { 0 };

            if (!WinUsb_ControlTransfer(m_Usb, Ask, Status, sizeof(Status), &Done, NULL) || Done < 4)
                break;
            if (MAKEWORD(Status[2], Status[3]) == PTP_OK)
                Ready = TRUE;
            else
                Sleep(100);
        }
        WinUsb_ResetPipe(m_Usb, m_In);
        WinUsb_ResetPipe(m_Usb, m_Out);
    }
    /* If not, the caller opens the phone again from the start */
    if (!Ready)
        m_Broken = TRUE;
    return Ready;
}

WORD CPtp::Command(WORD Code, INT Count, const DWORD *Params, PTPSINK Sink, PVOID Context)
{
    CONTAINER Ask, *Head = (CONTAINER *)m_Buffer;
    DWORD Transaction, Got = 0;
    ULONG Sent = 0;

    if (!m_Usb || m_Broken)
        return PTP_BROKEN;

    /* OpenSession is number 0, the others count from 1 */
    Transaction = Code == 0x1002 ? 0 : m_Transaction;
    m_Transaction = Transaction + 1 == 0xFFFFFFFF ? 1 : Transaction + 1;

    Ask.Length = HEADER_SIZE + Count * sizeof(DWORD);
    Ask.Type = TYPE_COMMAND;
    Ask.Code = Code;
    Ask.Transaction = Transaction;
    for (INT i = 0; i < Count; i++)
        Ask.Params[i] = Params[i];
    if (!WinUsb_WritePipe(m_Usb, m_Out, (PUCHAR)&Ask, Ask.Length, &Sent, NULL) || Sent != Ask.Length)
        goto Broken;

    for (INT Empty = 0;;)
    {
        ULONGLONG Left;
        DWORD Piece;
        BOOL Endless;

        if (!Read(m_Buffer, m_Packet, &Got))
            goto Broken;
        if (!Got)
        {
            /* The end of data that filled its last packet, not an answer yet */
            if (++Empty > 8)
                goto Broken;
            continue;
        }
        if (Got < HEADER_SIZE || Head->Length < HEADER_SIZE)
            goto Broken;
        if (Head->Type == TYPE_RESPONSE)
        {
            /* A late answer to something that was stopped before */
            if (Head->Transaction != Transaction && Head->Transaction && ++Empty <= 8)
                continue;
            return Head->Code ? Head->Code : PTP_BROKEN;
        }
        if (Head->Type != TYPE_DATA)
            goto Broken;

        /* 4 GB or more has no length: then it ends with a packet that isn't full */
        Endless = Head->Length == 0xFFFFFFFF;
        Left = Endless ? ~0ULL : Head->Length - HEADER_SIZE;
        Piece = Got - HEADER_SIZE;
        if (Piece > Left)
            goto Broken;
        if (Piece && Sink && !Sink(Context, m_Buffer + HEADER_SIZE, Piece))
        {
            Cancel(Transaction);
            return PTP_ACCESS_DENIED;
        }
        Left -= Piece;
        /* Some send the header alone, so only a short packet after that means the end */
        if (Endless && Got != HEADER_SIZE && Got < m_Packet)
            Left = 0;
        while (Left)
        {
            DWORD Want = BUFFER_SIZE;

            if (!Endless && Left < BUFFER_SIZE)
                Want = ((DWORD)Left + m_Packet - 1) / m_Packet * m_Packet;
            if (!Read(m_Buffer, Want, &Got))
                goto Broken;
            if (!Endless && (Got > Left || (!Got && ++Empty > 8)))
                goto Broken;
            if (Got && Sink && !Sink(Context, m_Buffer, Got))
            {
                Cancel(Transaction);
                return PTP_ACCESS_DENIED;
            }
            if (Endless && Got < Want)
                break;
            Left -= Got;
        }
    }

Broken:
    m_Broken = TRUE;
    return PTP_BROKEN;
}

struct CMemory
{
    BYTE *Data;
    DWORD Length, Room, Max;
    BOOL Failed;
};

static BOOL CALLBACK MemorySink(PVOID Context, const BYTE *Data, DWORD Length)
{
    CMemory *Memory = (CMemory *)Context;

    if (Memory->Failed || Length > Memory->Max - Memory->Length)
    {
        Memory->Failed = TRUE;
        return TRUE;        /* read on and forget it: simpler than stopping the phone */
    }
    if (Memory->Length + Length > Memory->Room)
    {
        DWORD Room = min(Memory->Max, max(Memory->Room * 2, Memory->Length + Length + 1024));
        BYTE *New = (BYTE *)realloc(Memory->Data, Room);
        if (!New)
        {
            Memory->Failed = TRUE;
            return TRUE;
        }
        Memory->Data = New;
        Memory->Room = Room;
    }
    CopyMemory(Memory->Data + Memory->Length, Data, Length);
    Memory->Length += Length;
    return TRUE;
}

WORD CPtp::CommandToMemory(WORD Code, INT Count, const DWORD *Params, DWORD Max, BYTE **Data, DWORD *Length)
{
    CMemory Memory = { NULL, 0, 0, Max, FALSE };
    WORD Result = Command(Code, Count, Params, MemorySink, &Memory);

    *Data = NULL;
    *Length = 0;
    if (Result == PTP_OK && !Memory.Failed && Memory.Data)
    {
        *Data = Memory.Data;
        *Length = Memory.Length;
        return Result;
    }
    free(Memory.Data);
    return Result == PTP_OK ? PTP_ACCESS_DENIED : Result;
}

void CPtp::ReadDeviceInfo()
{
    BYTE *Data;
    DWORD Length;
    WCHAR Skip[256], Maker[128];

    if (CommandToMemory(0x1001, 0, NULL, 65536, &Data, &Length) != PTP_OK)
        return;
    CReader Reader(Data, Length);
    Reader.Skip(2 + 4 + 2);
    Reader.Text(Skip, _countof(Skip));
    Reader.Skip(2);
    HasThumbs = Reader.WordsHave(0x100A, 0x101B, &HasPartial);
    for (INT i = 0; i < 4; i++)
        Reader.WordsHave(0, 0, NULL);
    Reader.Text(Maker, _countof(Maker));
    Reader.Text(Name, _countof(Name));
    Reader.Text(Skip, _countof(Skip));
    Reader.Text(Serial, _countof(Serial));
    if (Reader.Bad)
        Name[0] = Serial[0] = 0;
    if (!Name[0])
        lstrcpynW(Name, Maker, _countof(Name));
    free(Data);
}

WORD CPtp::List(WORD Code, INT Count, const DWORD *Params, DWORD **Items, DWORD *Found)
{
    BYTE *Data;
    DWORD Length, Number;
    WORD Result = CommandToMemory(Code, Count, Params, MAX_LIST, &Data, &Length);

    *Items = NULL;
    *Found = 0;
    if (Result != PTP_OK)
        return Result;
    CReader Reader(Data, Length);
    Number = min(Reader.Number(4), (Length - min(Length, 4)) / 4);
    /* In place: the numbers only move forward by one */
    for (DWORD i = 0; i < Number; i++)
        ((DWORD *)Data)[i] = Reader.Number(4);
    *Items = (DWORD *)Data;
    *Found = Number;
    return Result;
}

WORD CPtp::Storages(DWORD **Items, DWORD *Count)
{
    return List(0x1004, 0, NULL, Items, Count);
}

WORD CPtp::Objects(DWORD Storage, DWORD Parent, DWORD **Items, DWORD *Count)
{
    DWORD Params[3] = { Storage, 0, Parent };
    return List(0x1007, 3, Params, Items, Count);
}

/* A name from a phone becomes the name of a file here, so nothing gets through that could mean another folder */
static void CleanName(LPWSTR Name)
{
    LPWSTR p;
    INT Length;

    for (p = Name; *p; p++)
        if (*p < 32 || wcschr(L"\\/:*?\"<>|", *p))
            *p = L'_';
    for (Length = lstrlenW(Name); Length && (Name[Length - 1] == L'.' || Name[Length - 1] == L' '); )
        Name[--Length] = 0;
}

static BOOL ReadDate(LPCWSTR Text, SYSTEMTIME *Date)
{
    INT Digits[14], n = 0;
    FILETIME ft;
    LPCWSTR p;

    /* 20261231T184500, maybe with .0 and Z or +0100 behind it. It is the time on the phone's own clock. */
    for (p = Text; *p && n < 14; p++)
    {
        if (*p >= L'0' && *p <= L'9')
            Digits[n++] = *p - L'0';
        else if (n != 8 || *p != L'T')
            break;
    }
    ZeroMemory(Date, sizeof(*Date));
    if (n != 8 && n != 14)
        return FALSE;
    Date->wYear = Digits[0] * 1000 + Digits[1] * 100 + Digits[2] * 10 + Digits[3];
    Date->wMonth = Digits[4] * 10 + Digits[5];
    Date->wDay = Digits[6] * 10 + Digits[7];
    if (n == 14)
    {
        Date->wHour = Digits[8] * 10 + Digits[9];
        Date->wMinute = Digits[10] * 10 + Digits[11];
        Date->wSecond = Digits[12] * 10 + Digits[13];
    }
    if (Date->wYear < 1980 || !SystemTimeToFileTime(Date, &ft))
    {
        ZeroMemory(Date, sizeof(*Date));
        return FALSE;
    }
    return TRUE;
}

WORD CPtp::Info(DWORD Object, PTPINFO *Info)
{
    BYTE *Data;
    DWORD Length;
    WCHAR Taken[64], Changed[64];
    WORD Result = CommandToMemory(0x1008, 1, &Object, 65536, &Data, &Length);

    ZeroMemory(Info, sizeof(*Info));
    if (Result != PTP_OK)
        return Result;
    CReader Reader(Data, Length);
    Reader.Skip(4);
    Info->Format = (WORD)Reader.Number(2);
    Reader.Skip(2);
    Info->Size = Reader.Number(4);
    Reader.Skip(2 + 6 * 4);
    Info->Parent = Reader.Number(4);
    Reader.Skip(2 + 4 + 4);
    Reader.Text(Info->Name, _countof(Info->Name));
    if (Reader.Bad)
        Result = PTP_ACCESS_DENIED;
    Reader.Text(Taken, _countof(Taken));
    Reader.Text(Changed, _countof(Changed));
    if (!ReadDate(Taken, &Info->Taken))
        ReadDate(Changed, &Info->Taken);
    CleanName(Info->Name);
    free(Data);
    return Result;
}

WORD CPtp::Thumb(DWORD Object, BYTE **Data, DWORD *Length)
{
    return CommandToMemory(0x100A, 1, &Object, MAX_THUMB, Data, Length);
}

WORD CPtp::Get(DWORD Object, PTPSINK Sink, PVOID Context)
{
    return Command(0x1009, 1, &Object, Sink, Context);
}
