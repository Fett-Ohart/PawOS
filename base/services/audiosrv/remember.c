/*
 * PROJECT:     PawOS Audio Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remembers the volume and mute the user gave a program
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Kept in the user's own part of the registry, by the path of the program.
 * Only programs whose volume was changed are in there: at full volume and not
 * muted, the entry goes away again. So this is no list of what a user runs.
 */

#define WIN32_NO_STATUS
#include "audiosrv.h"
#include "remember.h"

#include <ndk/psfuncs.h>
#include <sddl.h>
#include <stdio.h>
#include <winreg.h>

#define FULL_VOLUME     10000
#define MUTED           0x80000000

/* Fills in who runs the program and where it is. Program is empty when that can't be found. */
VOID
IdentifyProgram(HANDLE Process, PPROGRAM Program)
{
    union
    {
        TOKEN_USER User;
        UCHAR Bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } User;
    union
    {
        UNICODE_STRING String;
        UCHAR Bytes[sizeof(UNICODE_STRING) + sizeof(Program->Path)];
    } Name;
    HANDLE Token;
    PWSTR Sid = NULL;
    ULONG Length;

    memset(Program, 0, sizeof(*Program));

    if (!OpenProcessToken(Process, TOKEN_QUERY, &Token))
        return;
    if (GetTokenInformation(Token, TokenUser, &User, sizeof(User), &Length))
        ConvertSidToStringSidW(User.User.User.Sid, &Sid);
    CloseHandle(Token);
    if (!Sid)
        return;

    if (wcslen(Sid) < RTL_NUMBER_OF(Program->User) &&
        NT_SUCCESS(NtQueryInformationProcess(Process, ProcessImageFileNameWin32,
                                             &Name, sizeof(Name), NULL)) &&
        Name.String.Length && Name.String.Length < sizeof(Program->Path))
    {
        wcscpy(Program->User, Sid);
        memcpy(Program->Path, Name.String.Buffer, Name.String.Length);
    }
    LocalFree(Sid);
}

static VOID
GetKeyName(const PROGRAM *Program, BOOL Recording, PWSTR KeyName, SIZE_T Count)
{
    _snwprintf(KeyName, Count, L"%s\\Software\\PawOS\\Sound\\Programs\\%s",
               Program->User, Recording ? L"Recording" : L"Playing");
    KeyName[Count - 1] = UNICODE_NULL;
}

/* FALSE when there is nothing to remember */
BOOL
RecallVolume(const PROGRAM *Program, BOOL Recording, float *Volume, PULONG Mute)
{
    WCHAR KeyName[MAX_PATH];
    ULONG Value, Type, Size = sizeof(Value);
    LONG Error;
    HKEY Key;

    if (!Program->Path[0])
        return FALSE;

    GetKeyName(Program, Recording, KeyName, RTL_NUMBER_OF(KeyName));
    if (RegOpenKeyExW(HKEY_USERS, KeyName, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    Error = RegQueryValueExW(Key, Program->Path, NULL, &Type, (PBYTE)&Value, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS || Type != REG_DWORD || Size != sizeof(Value))
        return FALSE;

    *Mute = (Value & MUTED) != 0;
    Value &= ~MUTED;
    *Volume = Value < FULL_VOLUME ? (float)Value / FULL_VOLUME : 1.0f;
    return TRUE;
}

VOID
RememberVolume(const PROGRAM *Program, BOOL Recording, float Volume, BOOL Mute)
{
    WCHAR KeyName[MAX_PATH];
    ULONG Value = (ULONG)(Volume * FULL_VOLUME + 0.5f);
    HKEY Key;

    if (!Program->Path[0])
        return;

    GetKeyName(Program, Recording, KeyName, RTL_NUMBER_OF(KeyName));
    if (Value >= FULL_VOLUME && !Mute)
    {
        if (RegOpenKeyExW(HKEY_USERS, KeyName, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
            return;
        RegDeleteValueW(Key, Program->Path);
    }
    else
    {
        if (RegCreateKeyExW(HKEY_USERS, KeyName, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
            return;
        if (Mute)
            Value |= MUTED;
        RegSetValueExW(Key, Program->Path, 0, REG_DWORD, (PBYTE)&Value, sizeof(Value));
    }
    RegCloseKey(Key);
}

static VOID
GetDeviceKeyName(const PROGRAM *Program, BOOL Recording, PWSTR KeyName, SIZE_T Count)
{
    _snwprintf(KeyName, Count, L"%s\\Software\\PawOS\\Sound\\Programs\\%s",
               Program->User, Recording ? L"RecordingFrom" : L"PlayingTo");
    KeyName[Count - 1] = UNICODE_NULL;
}

VOID
RecallDevice(const PROGRAM *Program, BOOL Recording, GUID *Device)
{
    WCHAR KeyName[MAX_PATH];
    ULONG Type, Size = sizeof(*Device);
    HKEY Key;

    memset(Device, 0, sizeof(*Device));
    if (!Program->Path[0])
        return;

    GetDeviceKeyName(Program, Recording, KeyName, RTL_NUMBER_OF(KeyName));
    if (RegOpenKeyExW(HKEY_USERS, KeyName, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return;
    if (RegQueryValueExW(Key, Program->Path, NULL, &Type, (PBYTE)Device, &Size) != ERROR_SUCCESS ||
        Type != REG_BINARY || Size != sizeof(*Device))
    {
        memset(Device, 0, sizeof(*Device));
    }
    RegCloseKey(Key);
}

VOID
RememberDevice(const PROGRAM *Program, BOOL Recording, const GUID *Device)
{
    static const GUID Zero;
    WCHAR KeyName[MAX_PATH];
    HKEY Key;

    if (!Program->Path[0])
        return;

    GetDeviceKeyName(Program, Recording, KeyName, RTL_NUMBER_OF(KeyName));
    if (IsEqualGUID(Device, &Zero))
    {
        if (RegOpenKeyExW(HKEY_USERS, KeyName, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
            return;
        RegDeleteValueW(Key, Program->Path);
    }
    else
    {
        if (RegCreateKeyExW(HKEY_USERS, KeyName, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
            return;
        RegSetValueExW(Key, Program->Path, 0, REG_BINARY, (const BYTE *)Device, sizeof(*Device));
    }
    RegCloseKey(Key);
}
