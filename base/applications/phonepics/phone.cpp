/*
 * PROJECT:     PawOS Phone Photos
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The thread that talks to the phone: finds the pictures, gets small ones, copies the big ones
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing on the phone is changed. What was copied once is noted down per phone (AppData\PawOS\Phone Photos), so
 * a picture that somebody has deleted from the PC on purpose doesn't come back as "new".
 */

#include "precomp.h"
#include <gdiplus.h>

using namespace Gdiplus;

#define MAX_DEPTH       6
#define MAX_PICTURES    200000
#define EXTRA_ROOM      (64ULL * 1024 * 1024)
#define FULL_FOR_SMALL  (16 * 1024 * 1024)

CPhone g_Phone;

static HWND s_hwnd;
static HANDLE s_hWake;
static LONG s_Stop, s_CopyAsked, s_Posted;
static CPtp s_Ptp;
static WCHAR s_Path[MAX_PATH], s_Place[MAX_PATH];

/* What has been copied from this phone before, as hashes of name, size and date */
static ULONGLONG *s_Had;
static DWORD s_cHad, s_HadRoom;
static WCHAR s_HadFile[MAX_PATH];

struct CLock
{
    CLock() { EnterCriticalSection(&g_Phone.Lock); }
    ~CLock() { LeaveCriticalSection(&g_Phone.Lock); }
};

static void Changed()
{
    /* One waiting message is enough */
    if (!InterlockedExchange(&s_Posted, 1))
        PostMessageW(s_hwnd, WM_PHONE_CHANGED, 0, 0);
}

static void SetState(PHONESTATE State)
{
    {
        CLock Lock;
        if (g_Phone.State == State)
            return;
        g_Phone.State = State;
    }
    Changed();
}

static void Forget()
{
    {
        CLock Lock;
        for (DWORD i = 0; i < g_Phone.Count; i++)
        {
            if (g_Phone.Pictures[i]->Small)
                DeleteObject(g_Phone.Pictures[i]->Small);
            free(g_Phone.Pictures[i]);
        }
        g_Phone.Count = 0;
        g_Phone.Name[0] = 0;
        g_Phone.State = PHONE_NONE;
    }
    free(s_Had);
    s_Had = NULL;
    s_cHad = s_HadRoom = 0;
    s_HadFile[0] = 0;
    s_Path[0] = 0;
    s_Ptp.Close();
    Changed();
}

/* The path of the first phone or camera, if there is one */
static BOOL FindPhone(LPWSTR Path, DWORD Max)
{
    HDEVINFO Set = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_PAWOS_PHONE, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    SP_DEVICE_INTERFACE_DATA Data = { sizeof(Data) };
    BOOL Found = FALSE;

    if (Set == INVALID_HANDLE_VALUE)
        return FALSE;
    for (DWORD i = 0; !Found && SetupDiEnumDeviceInterfaces(Set, NULL, &GUID_DEVINTERFACE_PAWOS_PHONE, i, &Data); i++)
    {
        BYTE Buffer[1024];
        PSP_DEVICE_INTERFACE_DETAIL_DATA_W Detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)Buffer;

        Detail->cbSize = sizeof(*Detail);
        if ((Data.Flags & SPINT_ACTIVE) && SetupDiGetDeviceInterfaceDetailW(Set, &Data, Detail, sizeof(Buffer), NULL, NULL))
            Found = SUCCEEDED(StringCchCopyW(Path, Max, Detail->DevicePath));
    }
    SetupDiDestroyDeviceInfoList(Set);
    return Found;
}

static BOOL IsStillThere()
{
    WCHAR Path[MAX_PATH];
    return FindPhone(Path, _countof(Path)) && !lstrcmpiW(Path, s_Path);
}

/* 0 = neither, 1 = photo, 2 = video. Everything else on a phone is none of our business, and no program gets in. */
static INT KindOf(LPCWSTR Name)
{
    static const WCHAR Photos[] = L"jpg\0jpeg\0jpe\0png\0gif\0bmp\0heic\0heif\0webp\0avif\0tif\0tiff\0dng\0raw\0arw\0cr2\0cr3\0nef\0orf\0rw2\0raf\0pef\0srw\0";
    static const WCHAR Videos[] = L"mp4\0mov\0m4v\0" L"3gp\0" L"3g2\0avi\0mpg\0mpeg\0mts\0m2ts\0mkv\0webm\0wmv\0";
    LPCWSTR Ext = wcsrchr(Name, L'.'), p;

    if (!Ext || Ext == Name)
        return 0;
    for (p = Photos; *p; p += lstrlenW(p) + 1)
        if (!lstrcmpiW(p, Ext + 1))
            return 1;
    for (p = Videos; *p; p += lstrlenW(p) + 1)
        if (!lstrcmpiW(p, Ext + 1))
            return 2;
    return 0;
}

static ULONGLONG HashOf(const CPicture *Picture)
{
    ULONGLONG Hash = 14695981039346656037ULL;
    const BYTE *p;
    SIZE_T i;

#define ADD(data, size) \
    for (p = (const BYTE *)(data), i = 0; i < (size); i++) \
        Hash = (Hash ^ p[i]) * 1099511628211ULL
    ADD(Picture->Name, lstrlenW(Picture->Name) * sizeof(WCHAR));
    ADD(&Picture->Size, sizeof(Picture->Size));
    ADD(&Picture->Taken, sizeof(Picture->Taken));
#undef ADD
    return Hash;
}

static BOOL AddHad(ULONGLONG Hash)
{
    if (s_cHad == s_HadRoom)
    {
        DWORD Room = s_HadRoom ? s_HadRoom * 2 : 1024;
        ULONGLONG *New = (ULONGLONG *)realloc(s_Had, Room * sizeof(*New));
        if (!New)
            return FALSE;
        s_Had = New;
        s_HadRoom = Room;
    }
    s_Had[s_cHad++] = Hash;
    return TRUE;
}

static int __cdecl CompareHash(const void *a, const void *b)
{
    ULONGLONG x = *(const ULONGLONG *)a, y = *(const ULONGLONG *)b;
    return x < y ? -1 : x > y;
}

static BOOL IsHad(ULONGLONG Hash)
{
    return s_cHad && bsearch(&Hash, s_Had, s_cHad, sizeof(Hash), CompareHash) != NULL;
}

static void SafeName(LPCWSTR From, LPWSTR To, INT Max)
{
    INT i;

    for (i = 0; From[i] && i < Max - 1; i++)
        To[i] = From[i] < 32 || wcschr(L"\\/:*?\"<>|", From[i]) ? L'_' : From[i];
    while (i && (To[i - 1] == L' ' || To[i - 1] == L'.'))
        i--;
    To[i] = 0;
}

static void ReadHad()
{
    WCHAR Dir[MAX_PATH], Id[100];
    HANDLE File;
    ULONGLONG Hash;
    DWORD Got;

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, Dir)) ||
        !PathAppendW(Dir, L"PawOS\\Phone Photos"))
        return;
    SHCreateDirectoryExW(NULL, Dir, NULL);
    SafeName(s_Ptp.Serial[0] ? s_Ptp.Serial : g_Phone.Name, Id, 60);
    if (!Id[0] || FAILED(StringCchPrintfW(s_HadFile, _countof(s_HadFile), L"%s\\%s.had", Dir, Id)))
    {
        s_HadFile[0] = 0;
        return;
    }
    File = CreateFileW(s_HadFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    while (s_cHad < 4 * MAX_PICTURES && ReadFile(File, &Hash, sizeof(Hash), &Got, NULL) && Got == sizeof(Hash))
        AddHad(Hash);
    CloseHandle(File);
    qsort(s_Had, s_cHad, sizeof(*s_Had), CompareHash);
}

static void NoteHad(ULONGLONG Hash)
{
    HANDLE File;
    DWORD Done;

    if (!s_HadFile[0])
        return;
    File = CreateFileW(s_HadFile, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    WriteFile(File, &Hash, sizeof(Hash), &Done, NULL);
    CloseHandle(File);
}

static void AddPicture(DWORD Object, const PTPINFO *Info, INT Kind)
{
    CPicture *New = (CPicture *)calloc(1, sizeof(*New));
    FILETIME ft;

    if (!New)
        return;
    New->Object = Object;
    New->Size = Info->Size;
    New->Taken = Info->Taken;
    New->Video = Kind == 2;
    lstrcpynW(New->Name, Info->Name, _countof(New->Name));
    if (New->Taken.wYear && SystemTimeToFileTime(&New->Taken, &ft))
        New->Order = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    New->New = !IsHad(HashOf(New));

    CLock Lock;
    if (g_Phone.Count == g_Phone.Room)
    {
        DWORD Room = g_Phone.Room ? g_Phone.Room * 2 : 256;
        CPicture **List = (CPicture **)realloc(g_Phone.Pictures, Room * sizeof(*List));
        if (!List)
        {
            free(New);
            return;
        }
        g_Phone.Pictures = List;
        g_Phone.Room = Room;
    }
    DWORD Low = 0, High = g_Phone.Count;
    while (Low < High)
    {
        DWORD Middle = (Low + High) / 2;
        if (g_Phone.Pictures[Middle]->Order >= New->Order)
            Low = Middle + 1;
        else
            High = Middle;
    }
    MoveMemory(g_Phone.Pictures + Low + 1, g_Phone.Pictures + Low, (g_Phone.Count - Low) * sizeof(CPicture *));
    g_Phone.Pictures[Low] = New;
    g_Phone.Count++;
}

static void GetSmall(BOOL OnlyOne);

/* From the newest, which are at the end. TRUE as long as the phone answers. */
static BOOL ReadFolder(DWORD Storage, DWORD Parent, INT Depth)
{
    DWORD *Objects, Count;
    WORD Code = s_Ptp.Objects(Storage, Parent, &Objects, &Count);
    static ULONGLONG s_Last;

    if (Code == PTP_BROKEN)
        return FALSE;
    if (Code != PTP_OK)
        return TRUE;
    for (DWORD i = Count; i-- && !s_Ptp.IsBroken() && g_Phone.Count < MAX_PICTURES; )
    {
        PTPINFO Info;
        INT Kind;

        if (s_Ptp.Info(Objects[i], &Info) != PTP_OK || !Info.Name[0] || Info.Name[0] == L'.')
            continue;
        if (Info.Format == PTP_FORMAT_FOLDER)
        {
            /* At the top of the phone only the folders where pictures live, not music and what apps keep there */
            if (Depth == 0 && lstrcmpiW(Info.Name, L"DCIM") && lstrcmpiW(Info.Name, L"Pictures") &&
                lstrcmpiW(Info.Name, L"Movies"))
                continue;
            if (Depth < MAX_DEPTH)
                ReadFolder(Storage, Objects[i], Depth + 1);
            continue;
        }
        Kind = KindOf(Info.Name);
        if (!Kind)
            continue;
        AddPicture(Objects[i], &Info, Kind);
        if (GetTickCount64() - s_Last > 250)
        {
            s_Last = GetTickCount64();
            Changed();
            GetSmall(TRUE);
        }
    }
    free(Objects);
    return !s_Ptp.IsBroken();
}

static HBITMAP Shrink(const BYTE *Data, DWORD Length, INT *cx, INT *cy)
{
    HGLOBAL Memory = GlobalAlloc(GMEM_MOVEABLE, Length);
    IStream *Stream = NULL;
    HBITMAP Result = NULL;
    PVOID p;

    if (!Memory)
        return NULL;
    p = GlobalLock(Memory);
    CopyMemory(p, Data, Length);
    GlobalUnlock(Memory);
    if (FAILED(CreateStreamOnHGlobal(Memory, TRUE, &Stream)))
    {
        GlobalFree(Memory);
        return NULL;
    }
    {
        Bitmap Big(Stream, FALSE);
        INT w, h, tw = g_Phone.ThumbCx, th = g_Phone.ThumbCy;

        if (Big.GetLastStatus() == Ok && (w = Big.GetWidth()) > 0 && (h = Big.GetHeight()) > 0)
        {
            PropertyItem *Item;
            UINT cb = Big.GetPropertyItemSize(PropertyTagOrientation);

            /* Held sideways? The picture says so */
            if (cb >= sizeof(PropertyItem) && cb < 1024 && (Item = (PropertyItem *)malloc(cb)))
            {
                if (Big.GetPropertyItem(PropertyTagOrientation, cb, Item) == Ok && Item->type == PropertyTagTypeShort &&
                    Item->length >= 2)
                {
                    WORD Turn = *(WORD *)Item->value;
                    if (Turn == 3)
                        Big.RotateFlip(Rotate180FlipNone);
                    else if (Turn == 6)
                        Big.RotateFlip(Rotate90FlipNone);
                    else if (Turn == 8)
                        Big.RotateFlip(Rotate270FlipNone);
                    w = Big.GetWidth();
                    h = Big.GetHeight();
                }
                free(Item);
            }
            if (MulDiv(w, th, h) <= tw)
                tw = max(1, MulDiv(w, th, h));
            else
                th = max(1, MulDiv(h, tw, w));
            Bitmap Small(tw, th, PixelFormat32bppRGB);
            {
                Graphics g(&Small);
                g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                g.Clear(Color(255, 255, 255, 255));
                g.DrawImage(&Big, 0, 0, tw, th);
            }
            if (Small.GetHBITMAP(Color(255, 255, 255), &Result) != Ok)
                Result = NULL;
            *cx = tw;
            *cy = th;
        }
    }
    Stream->Release();
    return Result;
}

struct CWhole
{
    BYTE *Data;
    DWORD Length, Room;
};

static BOOL CALLBACK WholeSink(PVOID Context, const BYTE *Data, DWORD Length)
{
    CWhole *Whole = (CWhole *)Context;

    if (Length > Whole->Room - Whole->Length)
        return FALSE;
    CopyMemory(Whole->Data + Whole->Length, Data, Length);
    Whole->Length += Length;
    return TRUE;
}

/* The small pictures of what is on the screen, from the top. Stops when there is something more important. */
static void GetSmall(BOOL OnlyOne)
{
    while (!s_Ptp.IsBroken() && !s_CopyAsked)
    {
        DWORD Object = 0;
        ULONGLONG Size = 0;
        BYTE *Data = NULL;
        DWORD Length = 0;
        HBITMAP Small = NULL;
        INT cx = 0, cy = 0;
        BOOL Found = FALSE;
        INT Kind = 0;

        {
            CLock Lock;
            for (DWORD i = 0; i < g_Phone.Count && !Found; i++)
            {
                CPicture *p = g_Phone.Pictures[i];
                if (!p->Wanted || p->Tried)
                    continue;
                p->Tried = Found = TRUE;
                Object = p->Object;
                Size = p->Size;
                Kind = KindOf(p->Name);
            }
        }
        if (!Found)
            return;

        if (s_Ptp.HasThumbs)
            s_Ptp.Thumb(Object, &Data, &Length);
        if (Data)
            Small = Shrink(Data, Length, &cx, &cy);
        free(Data);
        /* No small one: shrink the whole picture, if it isn't huge */
        if (!Small && Kind == 1 && Size && Size <= FULL_FOR_SMALL)
        {
            CWhole Whole = { (BYTE *)malloc((SIZE_T)Size), 0, (DWORD)Size };
            if (Whole.Data && s_Ptp.Get(Object, WholeSink, &Whole) == PTP_OK && Whole.Length)
                Small = Shrink(Whole.Data, Whole.Length, &cx, &cy);
            free(Whole.Data);
        }
        if (Small)
        {
            CLock Lock;
            for (DWORD i = 0; i < g_Phone.Count; i++)
            {
                CPicture *p = g_Phone.Pictures[i];
                if (p->Object == Object && !p->Small)
                {
                    p->Small = Small;
                    p->cx = cx;
                    p->cy = cy;
                    Small = NULL;
                    break;
                }
            }
        }
        if (Small)
            DeleteObject(Small);
        else
            Changed();
        if (OnlyOne)
            return;
    }
}

struct CCopy
{
    HANDLE File;
    ULONGLONG Written, LastShown;
    DWORD Error;
};

static BOOL CALLBACK CopySink(PVOID Context, const BYTE *Data, DWORD Length)
{
    CCopy *Copy = (CCopy *)Context;
    DWORD Done;

    if (s_Stop)
        return FALSE;
    if (!WriteFile(Copy->File, Data, Length, &Done, NULL) || Done != Length)
    {
        Copy->Error = GetLastError() ? GetLastError() : ERROR_DISK_FULL;
        return FALSE;
    }
    Copy->Written += Length;
    {
        CLock Lock;
        g_Phone.CopyBytes += Length;
    }
    if (GetTickCount64() - Copy->LastShown > 150)
    {
        Copy->LastShown = GetTickCount64();
        Changed();
    }
    return TRUE;
}

/* IMG_0001.jpg, and if there is another one of that name, IMG_0001 (2).jpg */
static BOOL FreeName(LPCWSTR Folder, LPCWSTR Name, ULONGLONG Size, LPWSTR Path, BOOL *Same)
{
    LPCWSTR Ext = PathFindExtensionW(Name);

    *Same = FALSE;
    for (INT i = 1; i < 1000; i++)
    {
        WIN32_FILE_ATTRIBUTE_DATA Data;
        HRESULT hr;

        if (i == 1)
            hr = StringCchPrintfW(Path, MAX_PATH, L"%s\\%s", Folder, Name);
        else
            hr = StringCchPrintfW(Path, MAX_PATH, L"%s\\%.*s (%d)%s", Folder, (INT)(Ext - Name), Name, i, Ext);
        if (FAILED(hr))
            return FALSE;
        if (!GetFileAttributesExW(Path, GetFileExInfoStandard, &Data))
            return TRUE;
        /* Named and sized alike: it's the same one, copied before somebody lost our notes */
        if (!(Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && Size != 0xFFFFFFFF &&
            (((ULONGLONG)Data.nFileSizeHigh << 32) | Data.nFileSizeLow) == Size)
        {
            *Same = TRUE;
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL CopyOne(const CPicture *Picture, DWORD *Error)
{
    WCHAR Folder[MAX_PATH], Path[MAX_PATH], Part[MAX_PATH];
    CCopy Copy = { INVALID_HANDLE_VALUE, 0, 0, 0 };
    BOOL Same, Good;
    WORD Code;

    *Error = 0;
    if (Picture->Taken.wYear)
        StringCchPrintfW(Folder, _countof(Folder), L"%s\\%04u-%02u", g_Phone.Folder, Picture->Taken.wYear, Picture->Taken.wMonth);
    else
        StringCchCopyW(Folder, _countof(Folder), g_Phone.Folder);
    SHCreateDirectoryExW(NULL, Folder, NULL);
    if (!FreeName(Folder, Picture->Name, Picture->Size, Path, &Same))
    {
        *Error = ERROR_CANNOT_MAKE;
        return FALSE;
    }
    if (Same)
    {
        CLock Lock;
        g_Phone.CopyBytes += Picture->Size;
        return TRUE;
    }

    /* Under another name until it is whole, so that half a photo never looks like a photo */
    if (FAILED(StringCchPrintfW(Part, _countof(Part), L"%s.part", Path)))
    {
        *Error = ERROR_CANNOT_MAKE;
        return FALSE;
    }
    Copy.File = CreateFileW(Part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (Copy.File == INVALID_HANDLE_VALUE)
    {
        *Error = GetLastError();
        return FALSE;
    }
    Code = s_Ptp.Get(Picture->Object, CopySink, &Copy);
    Good = Code == PTP_OK && !Copy.Error && (Picture->Size == 0xFFFFFFFF || Copy.Written == Picture->Size);
    if (Good && Picture->Taken.wYear)
    {
        FILETIME Local, Utc;
        if (SystemTimeToFileTime(&Picture->Taken, &Local) && LocalFileTimeToFileTime(&Local, &Utc))
            SetFileTime(Copy.File, &Utc, NULL, &Utc);
    }
    if (!CloseHandle(Copy.File) && Good)
        Good = FALSE;
    if (Good && !MoveFileW(Part, Path))
    {
        Copy.Error = GetLastError();
        Good = FALSE;
    }
    if (!Good)
        DeleteFileW(Part);
    *Error = Copy.Error;
    return Good;
}

static BOOL CanWrite(LPCWSTR Folder)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;

    if (!Folder[0] || FAILED(StringCchPrintfW(Path, _countof(Path), L"%s\\phonepics.part", Folder)))
        return FALSE;
    File = CreateFileW(Path, GENERIC_WRITE | DELETE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(File);
    return TRUE;
}

static void CopyAll()
{
    COPYRESULT Result = COPY_DONE;
    ULARGE_INTEGER Free;
    CPicture *List = NULL;
    DWORD Count = 0;

    {
        CLock Lock;
        List = (CPicture *)calloc(max(g_Phone.Count, 1), sizeof(CPicture));
        g_Phone.CopyIndex = g_Phone.CopyGood = g_Phone.CopyBad = 0;
        g_Phone.CopyBytes = g_Phone.CopyTotal = g_Phone.CopyMissing = 0;
        g_Phone.CopyName[0] = 0;
        /* The oldest first: if it stops halfway, what is left is one piece */
        for (DWORD i = g_Phone.Count; List && i--; )
        {
            if (!g_Phone.Pictures[i]->Take)
                continue;
            g_Phone.Pictures[i]->Take = FALSE;
            List[Count] = *g_Phone.Pictures[i];
            g_Phone.CopyTotal += List[Count++].Size;
        }
        g_Phone.CopyCount = Count;
        g_Phone.Copy = Count ? COPY_RUNNING : COPY_NOTHING;
    }
    Changed();
    if (!Count)
    {
        free(List);
        return;
    }

    SHCreateDirectoryExW(NULL, g_Phone.Folder, NULL);
    if (!CanWrite(g_Phone.Folder))
        Result = COPY_NO_FOLDER;
    else if (GetDiskFreeSpaceExW(g_Phone.Folder, &Free, NULL, NULL) && Free.QuadPart < g_Phone.CopyTotal + EXTRA_ROOM)
    {
        CLock Lock;
        g_Phone.CopyMissing = g_Phone.CopyTotal + EXTRA_ROOM - Free.QuadPart;
        Result = COPY_NO_ROOM;
    }

    for (DWORD i = 0; i < Count && Result == COPY_DONE; i++)
    {
        DWORD Error;
        BOOL Good;

        {
            CLock Lock;
            g_Phone.CopyIndex = i + 1;
            lstrcpynW(g_Phone.CopyName, List[i].Name, _countof(g_Phone.CopyName));
        }
        Changed();
        Good = CopyOne(&List[i], &Error);
        if (Good)
        {
            ULONGLONG Hash = HashOf(&List[i]);
            NoteHad(Hash);
            CLock Lock;
            g_Phone.CopyGood++;
            for (DWORD j = 0; j < g_Phone.Count; j++)
            {
                if (g_Phone.Pictures[j]->Object == List[i].Object)
                    g_Phone.Pictures[j]->New = g_Phone.Pictures[j]->Picked = FALSE;
            }
        }
        else if (s_Stop)
            Result = COPY_STOPPED;
        else if (Error == ERROR_DISK_FULL)
        {
            CLock Lock;
            g_Phone.CopyMissing = max(g_Phone.CopyTotal - min(g_Phone.CopyBytes, g_Phone.CopyTotal), EXTRA_ROOM);
            Result = COPY_NO_ROOM;
        }
        else if (s_Ptp.IsBroken())
        {
            /* Pulled out, or only out of step? */
            WCHAR Path[MAX_PATH];
            lstrcpynW(Path, s_Path, _countof(Path));
            if (!IsStillThere() || !s_Ptp.Open(Path))
                Result = COPY_UNPLUGGED;
            else
            {
                CLock Lock;
                g_Phone.CopyBad++;
            }
        }
        else
        {
            CLock Lock;
            g_Phone.CopyBad++;
        }
        if (s_Stop && Result == COPY_DONE && i + 1 < Count)
            Result = COPY_STOPPED;
    }
    free(List);
    {
        CLock Lock;
        g_Phone.Copy = Result;
    }
    if (Result == COPY_NO_FOLDER)
        PostMessageW(s_hwnd, WM_PHONE_NO_FOLDER, 0, 0);
    if (g_Phone.CopyGood)
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, g_Phone.Folder, NULL);
    Changed();
}

/* My Pictures\Pixel 8, or in the place that the user has picked instead */
static void ChooseFolder()
{
    WCHAR Path[MAX_PATH], Name[64];

    CLock Lock;
    lstrcpynW(Path, s_Place, _countof(Path));
    if (!Path[0] && FAILED(SHGetFolderPathW(NULL, CSIDL_MYPICTURES | CSIDL_FLAG_CREATE, NULL, 0, Path)))
        Path[0] = 0;
    SafeName(g_Phone.Name, Name, _countof(Name));
    if (!Path[0] || !PathCombineW(g_Phone.Folder, Path, Name[0] ? Name : L"Phone"))
        g_Phone.Folder[0] = 0;
}

static void ReadPhone()
{
    DWORD *Storages, Count;
    WORD Code;

    Code = s_Ptp.Storages(&Storages, &Count);
    if (Code == PTP_BROKEN)
        return;
    if (Code != PTP_OK || !Count)
    {
        if (Code == PTP_OK)
            free(Storages);
        SetState(PHONE_LOCKED);
        return;
    }

    /* An empty phone is asked again and again: an iPhone shows its pictures only once somebody has tapped Allow */
    if (g_Phone.State != PHONE_READY)
        SetState(PHONE_READING);
    PostMessageW(s_hwnd, WM_PHONE_READY, 0, 0);
    for (DWORD i = 0; i < Count; i++)
    {
        /* The lower half is 0 for a slot without a card */
        if (LOWORD(Storages[i]) && !ReadFolder(Storages[i], PTP_ROOT, 0))
            break;
    }
    free(Storages);
    if (!s_Ptp.IsBroken())
    {
        {
            CLock Lock;
            /* "Plug it in again": it is */
            if (g_Phone.Copy == COPY_UNPLUGGED)
                g_Phone.Copy = COPY_NOTHING;
        }
        SetState(PHONE_READY);
    }
}

static DWORD WINAPI Worker(PVOID)
{
    GdiplusStartupInput Input;
    ULONG_PTR Token;
    INT Fails = 0;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    GdiplusStartup(&Token, &Input, NULL);
    for (;;)
    {
        PHONESTATE State = g_Phone.State;
        BOOL There = State != PHONE_NONE && IsStillThere();

        if (State != PHONE_NONE && (!There || (s_Ptp.IsBroken() && State != PHONE_BROKEN)))
        {
            Forget();
            State = PHONE_NONE;
        }
        if (State == PHONE_NONE || State == PHONE_BROKEN)
        {
            if (FindPhone(s_Path, _countof(s_Path)))
            {
                if (s_Ptp.Open(s_Path))
                {
                    Fails = 0;
                    {
                        CLock Lock;
                        lstrcpynW(g_Phone.Name, s_Ptp.Name, _countof(g_Phone.Name));
                    }
                    ReadHad();
                    ChooseFolder();
                    SetState(PHONE_LOCKED);
                }
                else if (++Fails >= 3)
                    SetState(PHONE_BROKEN);
            }
            else
                Fails = 0;
        }
        if (g_Phone.State == PHONE_LOCKED || (g_Phone.State == PHONE_READY && !g_Phone.Count))
            ReadPhone();
        if (g_Phone.State == PHONE_READY && !s_Ptp.IsBroken())
        {
            if (InterlockedExchange(&s_CopyAsked, 0))
                CopyAll();
            GetSmall(FALSE);
        }
        if (!s_CopyAsked || g_Phone.State != PHONE_READY)
            WaitForSingleObject(s_hWake, g_Phone.State == PHONE_READY ? 5000 : 1500);
    }
}

BOOL Phone_Start(HWND hwnd)
{
    s_hwnd = hwnd;
    InitializeCriticalSection(&g_Phone.Lock);
    s_hWake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE Thread = CreateThread(NULL, 0, Worker, NULL, 0, NULL);
    if (!Thread)
        return FALSE;
    CloseHandle(Thread);
    return TRUE;
}

void Phone_Wake()
{
    SetEvent(s_hWake);
}

void Phone_Copy(BOOL OnlyPicked)
{
    {
        CLock Lock;
        if (g_Phone.Copy == COPY_RUNNING || g_Phone.State != PHONE_READY)
            return;
        for (DWORD i = 0; i < g_Phone.Count; i++)
            g_Phone.Pictures[i]->Take = OnlyPicked ? g_Phone.Pictures[i]->Picked : g_Phone.Pictures[i]->New;
    }
    InterlockedExchange(&s_Stop, 0);
    InterlockedExchange(&s_CopyAsked, 1);
    SetEvent(s_hWake);
}

void Phone_SetPlace(LPCWSTR Path)
{
    {
        CLock Lock;
        lstrcpynW(s_Place, Path, _countof(s_Place));
    }
    ChooseFolder();
}

void Phone_Stop()
{
    InterlockedExchange(&s_Stop, 1);
}

/* The window has seen everything up to now */
void Phone_Seen()
{
    InterlockedExchange(&s_Posted, 0);
}
