/*
 * PROJECT:     PawOS Optional Extras
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The list of files, what this PC needs of it, and what is here already
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawextra.h"
#include <setupapi.h>
#include <mbedtls/sha256.h>

EXTRA *g_Extras;
UINT g_ExtraCount;

#define KEY L"SOFTWARE\\Rune Paw\\PawOS\\Extras"

static PSTR LoadText(UINT Id)
{
    HRSRC Resource = FindResourceW(NULL, MAKEINTRESOURCEW(Id), RT_RCDATA);
    DWORD Size = Resource ? SizeofResource(NULL, Resource) : 0;
    PSTR Text = Size ? malloc(Size + 1) : NULL;

    if (Text)
    {
        memcpy(Text, LockResource(LoadResource(NULL, Resource)), Size);
        Text[Size] = 0;
    }
    return Text;
}

#define DEVICES_ROOM (1 << 18)

/* Ids: one after the other, a 0 behind each and another one at the end */
static VOID AddIds(PWSTR All, SIZE_T *Length, PCWSTR Ids)
{
    for (; *Ids; Ids += wcslen(Ids) + 1)
    {
        SIZE_T Part = wcslen(Ids);

        if (*Length + Part + 2 > DEVICES_ROOM)
            break;
        memcpy(All + *Length, Ids, Part * sizeof(WCHAR));
        *Length += Part;
        All[(*Length)++] = L'\n';
    }
}

/*
 * When Setup asks with "/stick", the service that knows the devices isn't running yet. The kernel has written down what it
 * found: Enum\bus\device\instance. What was unplugged long ago can't be there in a new PawOS.
 */
static VOID LoadFromRegistry(HKEY Parent, UINT Depth, PWSTR All, SIZE_T *Length)
{
    static const PCWSTR Values[] = { L"HardwareID", L"CompatibleIDs" };
    WCHAR Name[256], Ids[2048];
    DWORD i, k, Size;
    HKEY Key;

    for (i = 0; Size = _countof(Name), RegEnumKeyExW(Parent, i, Name, &Size, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++)
    {
        if (RegOpenKeyExW(Parent, Name, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            continue;
        if (Depth < 2)
        {
            LoadFromRegistry(Key, Depth + 1, All, Length);
        }
        else
        {
            for (k = 0; k < _countof(Values); k++)
            {
                ZeroMemory(Ids, sizeof(Ids));
                Size = sizeof(Ids) - 2 * sizeof(WCHAR);
                if (RegQueryValueExW(Key, Values[k], NULL, NULL, (PBYTE)Ids, &Size) == ERROR_SUCCESS)
                    AddIds(All, Length, Ids);
            }
        }
        RegCloseKey(Key);
    }
}

/* All hardware ids and compatible ids of what is plugged in, one after the other, in capitals */
static PWSTR LoadDevices(VOID)
{
    HDEVINFO Set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    static const DWORD Kinds[] = { SPDRP_HARDWAREID, SPDRP_COMPATIBLEIDS };
    SIZE_T Length = 0;
    PWSTR All = calloc(DEVICES_ROOM, sizeof(WCHAR));
    WCHAR Ids[2048];
    DWORD i, k;
    HKEY Key;

    for (i = 0; All && Set != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(Set, i / 2, &Device); i++)
    {
        k = i % 2;
        ZeroMemory(Ids, sizeof(Ids));
        if (!SetupDiGetDeviceRegistryPropertyW(Set, &Device, Kinds[k], NULL, (PBYTE)Ids,
                                               sizeof(Ids) - 2 * sizeof(WCHAR), NULL))
            continue;
        AddIds(All, &Length, Ids);
    }
    if (Set != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(Set);
    if (!All)
        return NULL;
    if (!Length && RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum", 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        LoadFromRegistry(Key, 0, All, &Length);
        RegCloseKey(Key);
    }
    CharUpperW(All);
    return All;
}

/* Id: PCI\VEN_10EC&DEV_C822. A longer id in this PC fits as well, a different number doesn't */
static BOOL HasDevice(PCWSTR Devices, PCSTR Id)
{
    WCHAR Wide[128];
    PCWSTR At;

    if (!MultiByteToWideChar(CP_UTF8, 0, Id, -1, Wide, _countof(Wide)))
        return FALSE;
    CharUpperW(Wide);
    for (At = Devices; At && (At = wcsstr(At, Wide)); At++)
    {
        WCHAR After = At[wcslen(Wide)];
        if ((At == Devices || At[-1] == L'\n') && (After == L'\n' || After == L'&'))
            return TRUE;
    }
    return FALSE;
}

/* Cuts a line at its tabs. Returns the number of pieces */
static UINT Cut(PSTR Line, PSTR *Pieces, UINT Most)
{
    UINT Count = 0;

    while (Line && Count < Most)
    {
        Pieces[Count++] = Line;
        Line = strchr(Line, '\t');
        if (Line)
            *Line++ = 0;
    }
    return Count;
}

/* A target that climbs out of its folder can only be a mistake in the list */
static BOOL GoodTarget(PCSTR Target)
{
    return *Target && *Target != '\\' && !strchr(Target, ':') && !strchr(Target, '/') && !strstr(Target, "..");
}

/*
 * extras.lst, made by media/pawos/extras/make_list.py:
 *   part, target, size, sha256, member, package size, package sha256, licence, address
 * wifi.lst, made by the same script from the Wi-Fi drivers' list:
 *   chip, driver, hardware ids with spaces between them
 *   wifi, target, size, sha256, drivers with spaces between them, licence, address
 */
BOOL List_Load(VOID)
{
    PSTR Texts[2] = { LoadText(IDR_EXTRAS), LoadText(IDR_WIFI) }, Line, Next, Pieces[9];
    PWSTR Devices = NULL;
    CHAR Drivers[1024] = " ";
    UINT i, Room = 0;

    for (i = 0; i < 2; i++)
    {
        for (Line = Texts[i]; Line && *Line; Line++)
            Room += *Line == '\n';
        Room++;
    }
    g_Extras = calloc(Room, sizeof(EXTRA));
    if (!g_Extras || !Texts[0])
        return FALSE;

    for (i = 0; i < 2; i++)
    {
        for (Line = Texts[i]; Line; Line = Next)
        {
            EXTRA *Extra = &g_Extras[g_ExtraCount];
            UINT Count;

            Next = strchr(Line, '\n');
            if (Next)
                *Next++ = 0;
            Line[strcspn(Line, "\r")] = 0;
            if (!*Line || *Line == '#')
                continue;
            Count = Cut(Line, Pieces, _countof(Pieces));

            if (Count == 3 && !strcmp(Pieces[0], "chip"))
            {
                PSTR Id, State = NULL;

                if (!Devices)
                    Devices = LoadDevices();
                for (Id = strtok_s(Pieces[2], " ", &State); Id; Id = strtok_s(NULL, " ", &State))
                {
                    if (HasDevice(Devices, Id))
                    {
                        /* "*" in the list: licences and the like, for every chip */
                        if (!Drivers[1])
                            StringCchCatA(Drivers, _countof(Drivers), "* ");
                        StringCchCatA(Drivers, _countof(Drivers), Pieces[1]);
                        StringCchCatA(Drivers, _countof(Drivers), " ");
                        break;
                    }
                }
            }
            else if (Count == 7 && !strcmp(Pieces[0], "wifi") && GoodTarget(Pieces[1]))
            {
                PSTR Driver, State = NULL;
                CHAR Word[70];

                Extra->Part = PART_WIFI;
                Extra->Target = Pieces[1];
                Extra->Size = Extra->PackSize = strtoul(Pieces[2], NULL, 10);
                Extra->Sha = Extra->PackSha = Pieces[3];
                Extra->Member = "-";
                Extra->Licence = Pieces[5];
                Extra->Url = Pieces[6];
                for (Driver = strtok_s(Pieces[4], " ", &State); Driver; Driver = strtok_s(NULL, " ", &State))
                {
                    StringCchPrintfA(Word, _countof(Word), " %s ", Driver);
                    if (strstr(Drivers, Word))
                        Extra->Needed = TRUE;
                }
                g_ExtraCount++;
            }
            else if (Count == 9 && GoodTarget(Pieces[1]))
            {
                Extra->Part = !strcmp(Pieces[0], "video") ? PART_VIDEO : PART_PICTURES;
                Extra->Target = Pieces[1];
                Extra->Size = strtoul(Pieces[2], NULL, 10);
                Extra->Sha = Pieces[3];
                Extra->Member = Pieces[4];
                Extra->PackSize = strtoul(Pieces[5], NULL, 10);
                Extra->PackSha = Pieces[6];
                Extra->Licence = Pieces[7];
                Extra->Url = Pieces[8];
                Extra->Needed = TRUE;
                g_ExtraCount++;
            }
        }
    }
    free(Devices);
    return TRUE;
}

BOOL List_Path(const EXTRA *Extra, PWSTR Path)
{
    WCHAR Target[MAX_PATH];

    if (!MultiByteToWideChar(CP_UTF8, 0, Extra->Target, -1, Target, _countof(Target)))
        return FALSE;
    if (Extra->Part == PART_WIFI)
    {
        if (!GetSystemDirectoryW(Path, MAX_PATH) || !PathAppendW(Path, L"drivers\\firmware"))
            return FALSE;
    }
    else if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, SHGFP_TYPE_CURRENT, Path)) ||
             !PathAppendW(Path, L"PawOS Extras"))
    {
        return FALSE;
    }
    return PathAppendW(Path, Target);
}

BYTE *File_Read(PCWSTR Path, ULONG Size)
{
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    LARGE_INTEGER Length;
    BYTE *Data = NULL;
    DWORD Got = 0;

    if (File == INVALID_HANDLE_VALUE)
        return NULL;
    if (GetFileSizeEx(File, &Length) && Length.QuadPart == Size && Size)
        Data = malloc(Size);
    if (Data && (!ReadFile(File, Data, Size, &Got, NULL) || Got != Size))
    {
        free(Data);
        Data = NULL;
    }
    CloseHandle(File);
    return Data;
}

BOOL Sha_Is(const BYTE *Data, SIZE_T Size, PCSTR Sha)
{
    BYTE Digest[32];
    CHAR Text[65];
    INT i;

    if (mbedtls_sha256_ret(Data, Size, Digest, 0))
        return FALSE;
    for (i = 0; i < 32; i++)
        StringCchPrintfA(Text + i * 2, 3, "%02x", Digest[i]);
    return !_stricmp(Text, Sha);
}

VOID List_Look(VOID)
{
    WCHAR Path[MAX_PATH];
    UINT i;

    for (i = 0; i < g_ExtraCount; i++)
    {
        BYTE *Data;

        if (!g_Extras[i].Needed || !List_Path(&g_Extras[i], Path))
            continue;
        Data = File_Read(Path, g_Extras[i].Size);
        g_Extras[i].Here = Data && Sha_Is(Data, g_Extras[i].Size, g_Extras[i].Sha);
        free(Data);
    }
}

UINT List_Missing(VOID)
{
    UINT i, Count = 0;

    for (i = 0; i < g_ExtraCount; i++)
        Count += g_Extras[i].Needed && !g_Extras[i].Here;
    return Count;
}

BOOL Wanted_Get(VOID)
{
    DWORD On = 0, Size = sizeof(On);

    SHGetValueW(HKEY_LOCAL_MACHINE, KEY, L"Wanted", NULL, &On, &Size);
    return On == 1;
}

BOOL Wanted_Set(BOOL On)
{
    DWORD Value = !!On;

    return SHSetValueW(HKEY_LOCAL_MACHINE, KEY, L"Wanted", REG_DWORD, &Value, sizeof(Value)) == ERROR_SUCCESS;
}
