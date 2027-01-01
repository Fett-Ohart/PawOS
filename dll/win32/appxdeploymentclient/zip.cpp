/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reading the package file (a zip, also bigger than 4 GB)
 */
#include "appx.h"
#include <zlib.h>

WINE_DEFAULT_DEBUG_CHANNEL(appx);

static WORD Get16(const BYTE *p) { return p[0] | (p[1] << 8); }
static DWORD Get32(const BYTE *p) { return Get16(p) | ((DWORD)Get16(p + 2) << 16); }
static UINT64 Get64(const BYTE *p) { return Get32(p) | ((UINT64)Get32(p + 4) << 32); }

static int HexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* "My%20App/a.exe" is My App\a.exe. FALSE for names that would leave the package's own folder. */
static BOOL GoodName(const BYTE *Raw, DWORD Size, CStringW &Name)
{
    CStringA Bytes;
    for (DWORD i = 0; i < Size; i++)
    {
        int High, Low;
        if (Raw[i] == '%' && i + 2 < Size && (High = HexDigit(Raw[i + 1])) >= 0 && (Low = HexDigit(Raw[i + 2])) >= 0)
        {
            Bytes += (char)(High * 16 + Low);
            i += 2;
        }
        else
            Bytes += (char)Raw[i];
    }
    WCHAR Wide[1024];
    int Length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Bytes, Bytes.GetLength(), Wide, _countof(Wide) - 1);
    if (!Length)
        return FALSE;
    Wide[Length] = 0;
    for (int i = 0; i < Length; i++)
    {
        if (Wide[i] == '/')
            Wide[i] = '\\';
        if (Wide[i] < 32 || wcschr(L":*?\"<>|", Wide[i]))
            return FALSE;
    }
    Name = Wide;
    if (Name[0] == '\\')
        return FALSE;
    CStringW Parts = L"\\" + Name + L"\\";
    return Parts.Find(L"\\..\\") < 0 && Parts.Find(L"\\.\\") < 0 && Parts.Find(L"\\\\") < 0 && Parts.Find(L".\\") < 0 && Parts.Find(L" \\") < 0;
}

HRESULT CZip::ReadAt(UINT64 Offset, void *Data, DWORD Size)
{
    LARGE_INTEGER Position;
    DWORD Done;

    if (Offset > FileSize || Size > FileSize - Offset)
        return APPX_E_CORRUPT;
    Position.QuadPart = Offset;
    if (!SetFilePointerEx(File, Position, NULL, FILE_BEGIN) || !ReadFile(File, Data, Size, &Done, NULL))
        return HRESULT_FROM_WIN32(GetLastError());
    return Done == Size ? S_OK : APPX_E_CORRUPT;
}

void CZip::Close()
{
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    File = INVALID_HANDLE_VALUE;
    Entries.RemoveAll();
}

HRESULT CZip::Open(LPCWSTR Path)
{
    LARGE_INTEGER Size;
    HRESULT hr;

    Close();
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    if (!GetFileSizeEx(File, &Size))
        return HRESULT_FROM_WIN32(GetLastError());
    FileSize = Size.QuadPart;

    /* The end record sits in the last 64 KB */
    DWORD TailSize = (DWORD)min(FileSize, (UINT64)65557);
    CBytes Tail;
    Tail.SetCount(TailSize);
    if (TailSize < 22)
        return DEP_E_OPEN;
    if (FAILED(hr = ReadAt(FileSize - TailSize, Tail.GetData(), TailSize)))
        return hr;
    int End = -1;
    for (int i = TailSize - 22; i >= 0; i--)
        if (Get32(&Tail[i]) == 0x06054b50)
        {
            End = i;
            break;
        }
    if (End < 0)
        return DEP_E_OPEN;

    UINT64 Count = Get16(&Tail[End + 10]), DirSize = Get32(&Tail[End + 12]), DirOffset = Get32(&Tail[End + 16]);
    if (End >= 20 && Get32(&Tail[End - 20]) == 0x07064b50)
    {
        BYTE Big[56];
        if (FAILED(hr = ReadAt(Get64(&Tail[End - 20 + 8]), Big, sizeof(Big))))
            return hr;
        if (Get32(Big) != 0x06064b50)
            return APPX_E_CORRUPT;
        Count = Get64(Big + 32);
        DirSize = Get64(Big + 40);
        DirOffset = Get64(Big + 48);
    }
    if (DirSize > 256 * 1024 * 1024 || Count > DirSize / 46)
        return APPX_E_CORRUPT;

    CBytes Dir;
    if (!Dir.SetCount((size_t)DirSize))
        return E_OUTOFMEMORY;
    if (DirSize && FAILED(hr = ReadAt(DirOffset, Dir.GetData(), (DWORD)DirSize)))
        return hr;

    size_t At = 0;
    for (UINT64 n = 0; n < Count; n++)
    {
        if (At + 46 > DirSize || Get32(&Dir[At]) != 0x02014b50)
            return APPX_E_CORRUPT;
        const BYTE *p = &Dir[At];
        DWORD NameSize = Get16(p + 28), ExtraSize = Get16(p + 30), CommentSize = Get16(p + 32);
        if (At + 46 + NameSize + ExtraSize + CommentSize > DirSize)
            return APPX_E_CORRUPT;

        ZipEntry Entry;
        Entry.Method = Get16(p + 10);
        Entry.Crc = Get32(p + 16);
        Entry.Packed = Get32(p + 20);
        Entry.Size = Get32(p + 24);
        Entry.Offset = Get32(p + 42);
        const BYTE *x = p + 46 + NameSize, *xEnd = x + ExtraSize;
        while (x + 4 <= xEnd)
        {
            DWORD Id = Get16(x), Length = Get16(x + 2);
            x += 4;
            if (Length > (DWORD)(xEnd - x))
                break;
            if (Id == 1)
            {
                const BYTE *v = x, *vEnd = x + Length;
                if (Entry.Size == 0xffffffff && v + 8 <= vEnd) { Entry.Size = Get64(v); v += 8; }
                if (Entry.Packed == 0xffffffff && v + 8 <= vEnd) { Entry.Packed = Get64(v); v += 8; }
                if (Entry.Offset == 0xffffffff && v + 8 <= vEnd) { Entry.Offset = Get64(v); v += 8; }
            }
            x += Length;
        }
        At += 46 + NameSize + ExtraSize + CommentSize;
        if (NameSize && p[46 + NameSize - 1] == '/')
            continue;
        if (!GoodName(p + 46, NameSize, Entry.Name) || (Get16(p + 8) & 1))
        {
            ERR("Package %s has a file name that isn't allowed\n", debugstr_w(Path));
            return APPX_E_CORRUPT;
        }
        Entries.Add(Entry);
    }
    return S_OK;
}

int CZip::Find(LPCWSTR Name) const
{
    for (size_t i = 0; i < Entries.GetCount(); i++)
        if (!Entries[i].Name.CompareNoCase(Name))
            return (int)i;
    return -1;
}

HRESULT CZip::Extract(int Index, ZipSink &Sink)
{
    const ZipEntry &Entry = Entries[Index];
    BYTE Local[30];
    HRESULT hr;

    if (FAILED(hr = ReadAt(Entry.Offset, Local, sizeof(Local))))
        return hr;
    if (Get32(Local) != 0x04034b50 || (Entry.Method != 0 && Entry.Method != Z_DEFLATED))
        return APPX_E_CORRUPT;

    UINT64 From = Entry.Offset + 30 + Get16(Local + 26) + Get16(Local + 28), Left = Entry.Packed, Made = 0;
    DWORD Crc = crc32(0, NULL, 0);
    CBytes In, Out;
    z_stream z = { 0 };
    if (!In.SetCount(65536) || !Out.SetCount(65536))
        return E_OUTOFMEMORY;
    if (Entry.Method && inflateInit2(&z, -MAX_WBITS) != Z_OK)
        return E_OUTOFMEMORY;

    BOOL Ended = FALSE;
    while (SUCCEEDED(hr) && Left && !Ended)
    {
        DWORD Size = (DWORD)min(Left, (UINT64)In.GetCount());
        if (FAILED(hr = ReadAt(From, In.GetData(), Size)))
            break;
        From += Size;
        Left -= Size;
        if (!Entry.Method)
        {
            Crc = crc32(Crc, In.GetData(), Size);
            Made += Size;
            hr = Sink.Write(In.GetData(), Size);
            continue;
        }
        z.next_in = In.GetData();
        z.avail_in = Size;
        do
        {
            z.next_out = Out.GetData();
            z.avail_out = (uInt)Out.GetCount();
            int Status = inflate(&z, Z_NO_FLUSH);
            if (Status != Z_OK && Status != Z_STREAM_END && Status != Z_BUF_ERROR)
            {
                hr = APPX_E_CORRUPT;
                break;
            }
            DWORD Got = (DWORD)Out.GetCount() - z.avail_out;
            Made += Got;
            if (Made > Entry.Size)
            {
                hr = APPX_E_CORRUPT;
                break;
            }
            Crc = crc32(Crc, Out.GetData(), Got);
            if (Got && FAILED(hr = Sink.Write(Out.GetData(), Got)))
                break;
            Ended = Status == Z_STREAM_END;
        } while (!Ended && !z.avail_out);
    }
    if (Entry.Method)
        inflateEnd(&z);
    if (SUCCEEDED(hr) && (Made != Entry.Size || Crc != Entry.Crc))
        hr = APPX_E_CORRUPT;
    return hr;
}

class MemorySink : public ZipSink
{
public:
    MemorySink(CBytes &Data) : Data(Data), Used(0) {}
    HRESULT Write(const BYTE *Bytes, DWORD Size)
    {
        if (Size > Data.GetCount() - Used)
            return APPX_E_CORRUPT;
        memcpy(Data.GetData() + Used, Bytes, Size);
        Used += Size;
        return S_OK;
    }
    CBytes &Data;
    size_t Used;
};

HRESULT CZip::ReadAll(LPCWSTR Name, CBytes &Data, UINT64 Limit)
{
    int Index = Find(Name);
    if (Index < 0)
        return APPX_E_MISSING_FILE;
    if (Entries[Index].Size > Limit)
        return APPX_E_CORRUPT;
    if (!Data.SetCount((size_t)Entries[Index].Size))
        return E_OUTOFMEMORY;
    MemorySink Sink(Data);
    return Extract(Index, Sink);
}
