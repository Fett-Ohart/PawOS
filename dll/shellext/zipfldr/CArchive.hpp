/*
 * PROJECT:     ReactOS Zip Shell Extension
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Archives other than zip files (7z, rar, tar...)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* True for the kinds of archives that unpack.exe opens for us */
bool IsOtherArchive(PCWSTR path);

/* Starts unpack.exe, for example with L"/here" */
HRESULT RunUnpack(PCWSTR option, PCWSTR archive);

/*
 * What is inside an archive. The reading is done by unpack.exe, so that a nasty
 * archive can't take Explorer down.
 */
class CArchiveListing
{
    LONG m_Ref;
    CStringW m_Path;
    FILETIME m_Time;
    ULONG64 m_Size;

    struct ITEM
    {
        CStringW Name; /* With '/', folders end in one */
        ULONG64 Size;
        DWORD DosDate;
        bool Locked;
    };
    CAtlArray<ITEM> m_Items;

    CArchiveListing(PCWSTR path, const WIN32_FILE_ATTRIBUTE_DATA& info);
    void Load();

public:
    static CArchiveListing* Get(PCWSTR path); /* Call Release when done */
    void AddRef() { InterlockedIncrement(&m_Ref); }
    void Release() { if (!InterlockedDecrement(&m_Ref)) delete this; }

    BOOL GetItem(size_t index, CStringW& name, unz_file_info64& info) const;
};
