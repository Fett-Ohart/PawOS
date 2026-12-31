/*
 * PROJECT:     ReactOS Zip Shell Extension
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Archives other than zip files (7z, rar, tar...)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <listing.h>

/* A big archive can take long to read to the end. Show what we have by then. */
#define LIST_TIMEOUT    15000

bool IsOtherArchive(PCWSTR path)
{
    static const PCWSTR extensions[] =
    {
        L".7z", L".rar", L".tar", L".gz", L".tgz", L".bz2", L".tbz", L".tbz2", L".xz", L".txz", L".zst", L".tzst"
    };
    PCWSTR ext = PathFindExtensionW(path);
    for (size_t i = 0; i < _countof(extensions); ++i)
    {
        if (!_wcsicmp(ext, extensions[i]))
            return true;
    }
    return false;
}

static HANDLE StartUnpack(PCWSTR option, PCWSTR archive, HANDLE hOutput)
{
    /* With the full path, so that nobody can slip in another unpack.exe */
    WCHAR dir[MAX_PATH];
    if (!GetSystemDirectoryW(dir, _countof(dir)))
        return NULL;
    CStringW app = CStringW(dir) + L"\\unpack.exe";
    CStringW command = L"\"" + app + L"\" " + option + L" \"" + archive + L"\"";

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (hOutput)
    {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hOutput;
    }
    BOOL started = CreateProcessW(app, command.GetBuffer(), NULL, NULL, hOutput != NULL, 0, NULL, dir, &si, &pi);
    command.ReleaseBuffer();
    if (!started)
    {
        DPRINT1("Can't start %S: %lu\n", app.GetString(), GetLastError());
        return NULL;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

HRESULT RunUnpack(PCWSTR option, PCWSTR archive)
{
    HANDLE hProcess = StartUnpack(option, archive, NULL);
    if (!hProcess)
        return E_FAIL;
    CloseHandle(hProcess);
    return S_OK;
}

CArchiveListing::CArchiveListing(PCWSTR path, const WIN32_FILE_ATTRIBUTE_DATA& info)
    : m_Ref(1), m_Path(path), m_Time(info.ftLastWriteTime)
{
    m_Size = ((ULONG64)info.nFileSizeHigh << 32) | info.nFileSizeLow;
}

/* Every folder view, and every folder inside, asks for the same list. Remember the last one. */
CArchiveListing* CArchiveListing::Get(PCWSTR path)
{
    static CComAutoCriticalSection lock;
    static CArchiveListing* last = NULL;

    WIN32_FILE_ATTRIBUTE_DATA info = {};
    GetFileAttributesExW(path, GetFileExInfoStandard, &info);
    CArchiveListing* fresh = new CArchiveListing(path, info);

    lock.Lock();
    if (last && !last->m_Path.CompareNoCase(path) && last->m_Size == fresh->m_Size &&
        !CompareFileTime(&last->m_Time, &fresh->m_Time))
    {
        fresh->Release();
        fresh = last;
        fresh->AddRef();
        lock.Unlock();
        return fresh;
    }
    lock.Unlock();

    fresh->Load();

    lock.Lock();
    if (last)
        last->Release();
    last = fresh;
    fresh->AddRef();
    lock.Unlock();
    return fresh;
}

void CArchiveListing::Load()
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE hRead, hWrite;
    if (!CreatePipe(&hRead, &hWrite, &sa, 65536))
        return;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE hProcess = StartUnpack(L"/list", m_Path, hWrite);
    CloseHandle(hWrite);
    if (!hProcess)
    {
        CloseHandle(hRead);
        return;
    }

    CAtlArray<BYTE> data; /* Read, but not used yet */
    size_t used = 0;
    bool started = false, bad = false;
    DWORD begin = GetTickCount();
    while (!bad)
    {
        DWORD available = 0, read;
        if (!PeekNamedPipe(hRead, NULL, 0, NULL, &available, NULL))
            break; /* Finished */
        if (!available)
        {
            if (GetTickCount() - begin > LIST_TIMEOUT)
                break;
            /* The end of the program shows up as an error above */
            WaitForSingleObject(hProcess, 10);
            continue;
        }

        size_t have = data.GetCount();
        available = min(available, 65536);
        if (!data.SetCount(have + available) || !ReadFile(hRead, data.GetData() + have, available, &read, NULL))
            break;
        have += read;

        /* Don't trust the helper blindly: it has been reading a stranger's file */
        if (!started && have >= sizeof(DWORD))
        {
            DWORD magic;
            CopyMemory(&magic, data.GetData(), sizeof(magic));
            bad = magic != UNPACK_LIST_MAGIC;
            started = true;
            used = sizeof(magic);
        }
        while (started && !bad && have - used >= sizeof(UNPACK_ITEM))
        {
            UNPACK_ITEM raw;
            CopyMemory(&raw, data.GetData() + used, sizeof(raw));
            if (!raw.NameLength || raw.NameLength > UNPACK_NAME_MAX || m_Items.GetCount() >= UNPACK_LIST_MAX)
            {
                bad = true;
                break;
            }
            size_t cbName = raw.NameLength * sizeof(WCHAR);
            if (have - used < sizeof(raw) + cbName)
                break;

            WCHAR name[UNPACK_NAME_MAX + 1];
            CopyMemory(name, data.GetData() + used + sizeof(raw), cbName);
            name[raw.NameLength] = UNICODE_NULL;
            used += sizeof(raw) + cbName;

            ITEM item;
            item.Name = name;
            item.Name.Replace(L'\\', L'/');
            if (raw.Flags & UNPACK_ITEM_FOLDER)
                item.Name += L'/';
            item.Size = raw.Size;
            item.DosDate = raw.DosDate;
            item.Locked = !!(raw.Flags & UNPACK_ITEM_LOCKED);
            m_Items.Add(item);
        }

        MoveMemory(data.GetData(), data.GetData() + used, have - used);
        data.SetCount(have - used);
        used = 0;
    }

    CloseHandle(hRead); /* If it still runs, it stops at the next write */
    if (WaitForSingleObject(hProcess, 100) == WAIT_TIMEOUT)
        TerminateProcess(hProcess, 1);
    CloseHandle(hProcess);
}

BOOL CArchiveListing::GetItem(size_t index, CStringW& name, unz_file_info64& info) const
{
    if (index >= m_Items.GetCount())
        return FALSE;
    const ITEM& item = m_Items[index];
    ZeroMemory(&info, sizeof(info));
    name = item.Name;
    info.uncompressed_size = item.Size;
    info.dosDate = item.DosDate;
    info.flag = item.Locked ? MINIZIP_PASSWORD_FLAG : 0;
    return TRUE;
}
