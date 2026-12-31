/*
 * PROJECT:     PawOS Phone Photos
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Talking to phones and cameras: PTP, which MTP builds on
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Written from the public descriptions (ISO 15740, USB still image class, MTP 1.1). Only what reads: nothing here can
 * change or delete anything on the phone.
 */

#pragma once

#define PTP_OK                      0x2001
#define PTP_SESSION_NOT_OPEN        0x2003
#define PTP_OPERATION_NOT_SUPPORTED 0x2005
#define PTP_STORE_NOT_AVAILABLE     0x2013
#define PTP_ACCESS_DENIED           0x200F
#define PTP_DEVICE_BUSY             0x2019
#define PTP_SESSION_ALREADY_OPEN    0x201E
/* Ours: no answer, pulled out, or something that makes no sense */
#define PTP_BROKEN                  0

#define PTP_ALL_STORAGES            0xFFFFFFFF
#define PTP_ROOT                    0xFFFFFFFF
#define PTP_FORMAT_FOLDER           0x3001

struct PTPINFO
{
    WCHAR Name[128];        /* no path, no odd letters: safe as the name of a file */
    WORD Format;
    DWORD Parent;
    ULONGLONG Size;         /* 0xFFFFFFFF: 4 GB or more */
    SYSTEMTIME Taken;       /* wYear 0: unknown */
};

/* Gets the pieces of a file. FALSE stops it. */
typedef BOOL (CALLBACK *PTPSINK)(PVOID Context, const BYTE *Data, DWORD Length);

class CPtp
{
public:
    CPtp();
    ~CPtp() { Close(); }

    BOOL Open(LPCWSTR Path);            /* what SetupDi calls the device */
    void Close();
    BOOL IsBroken() const { return m_Broken; }

    WCHAR Name[128];                    /* "Pixel 8", or empty */
    WCHAR Serial[128];
    BOOL HasThumbs, HasPartial;

    /* Both give a list to be freed with free() */
    WORD Storages(DWORD **List, DWORD *Count);
    WORD Objects(DWORD Storage, DWORD Parent, DWORD **List, DWORD *Count);
    WORD Info(DWORD Object, PTPINFO *Info);
    WORD Thumb(DWORD Object, BYTE **Data, DWORD *Length);
    WORD Get(DWORD Object, PTPSINK Sink, PVOID Context);

private:
    WORD Command(WORD Code, INT Count, const DWORD *Params, PTPSINK Sink, PVOID Context);
    WORD CommandToMemory(WORD Code, INT Count, const DWORD *Params, DWORD Max, BYTE **Data, DWORD *Length);
    WORD List(WORD Code, INT Count, const DWORD *Params, DWORD **Items, DWORD *Found);
    BOOL Read(BYTE *Data, DWORD Length, DWORD *Done);
    BOOL Cancel(DWORD Transaction);
    void ReadDeviceInfo();

    HANDLE m_File;
    WINUSB_INTERFACE_HANDLE m_Usb;
    UCHAR m_In, m_Out, m_Interface;
    DWORD m_Packet, m_Transaction;
    BOOL m_Broken;
    BYTE *m_Buffer;
};
