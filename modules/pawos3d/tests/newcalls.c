/*
 * PROJECT:     PawOS 3D
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Checks the newer file and processor calls games ask kernel32 for (CreateFile2 and friends), and the network notices
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * x86_64-w64-mingw32-gcc -O2 -s -static newcalls.c -o newcalls.exe (also builds with i686)
 */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef DWORD (WINAPI *notify_t)(USHORT, void *, void *, BOOLEAN, HANDLE *);
typedef DWORD (WINAPI *cancel_t)(HANDLE);
static int wrong, called;
static void WINAPI told(void *context, void *row, int type) { if (context == &called && !row && type == 3) called++; }

#define CHECK(x) do { int ok_ = !!(x); printf("%s  %s (error %lu)\n", ok_ ? "right" : "WRONG", #x, GetLastError()); if (!ok_) wrong++; } while (0)
#define GET(n) n##_t p##n = (n##_t)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), #n)

typedef struct { DWORD size, attributes, flags, qos; LPSECURITY_ATTRIBUTES security; HANDLE template; } extra;
typedef HANDLE (WINAPI *CreateFile2_t)(LPCWSTR, DWORD, DWORD, DWORD, extra *);
typedef DWORD (WINAPI *GetTempPath2W_t)(DWORD, LPWSTR);
typedef BOOL (WINAPI *SetThreadIdealProcessorEx_t)(HANDLE, PROCESSOR_NUMBER *, PROCESSOR_NUMBER *);
typedef LONG (WINAPI *GetPackageFamilyName_t)(HANDLE, UINT32 *, PWSTR);

int main(void)
{
    GET(CreateFile2); GET(GetTempPath2W); GET(SetThreadIdealProcessorEx); GET(GetPackageFamilyName);
    WCHAR name[MAX_PATH], temp[MAX_PATH], temp2[MAX_PATH];
    extra e = { sizeof(e) };
    PROCESSOR_NUMBER zero = { 0 }, before = { 9, 9, 9 };
    char text[8] = "";
    DWORD n;
    HANDLE f;

    CHECK(pCreateFile2 && pGetTempPath2W && pSetThreadIdealProcessorEx && pGetPackageFamilyName);
    if (wrong) goto end;

    n = GetTempPathW(MAX_PATH, temp);
    CHECK(pGetTempPath2W(MAX_PATH, temp2) == n && !lstrcmpW(temp, temp2));
    wsprintfW(name, L"%snewcalls-%lu.txt", temp, GetCurrentProcessId());

    CHECK(pCreateFile2(name, GENERIC_READ, 0, OPEN_EXISTING, NULL) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND);
    f = pCreateFile2(name, GENERIC_WRITE, 0, CREATE_NEW, NULL);
    CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, "paw", 3, &n, NULL) && n == 3);
    CHECK(pCreateFile2(name, GENERIC_READ, 0, OPEN_EXISTING, NULL) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION);
    CloseHandle(f);
    CHECK(pCreateFile2(name, GENERIC_WRITE, 0, CREATE_NEW, NULL) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS);

    CHECK(pCreateFile2(temp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, &e) == INVALID_HANDLE_VALUE);
    e.flags = FILE_FLAG_BACKUP_SEMANTICS;
    f = pCreateFile2(temp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, &e);
    CHECK(f != INVALID_HANDLE_VALUE);
    CloseHandle(f);

    e.flags = FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_SEQUENTIAL_SCAN;
    e.attributes = FILE_ATTRIBUTE_NORMAL;
    f = pCreateFile2(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, OPEN_EXISTING, &e);
    CHECK(f != INVALID_HANDLE_VALUE && ReadFile(f, text, 7, &n, NULL) && n == 3 && !strcmp(text, "paw"));
    CloseHandle(f);
    CHECK(GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES);

    CHECK(pSetThreadIdealProcessorEx(GetCurrentThread(), &zero, &before) && !before.Group && !before.Reserved);
    before.Number = 9;
    CHECK(pSetThreadIdealProcessorEx(GetCurrentThread(), &zero, &before) && !before.Number);
    zero.Group = 7;
    CHECK(!pSetThreadIdealProcessorEx(GetCurrentThread(), &zero, NULL) && GetLastError() == ERROR_INVALID_PARAMETER);

    n = 0;
    CHECK(pGetPackageFamilyName(GetCurrentProcess(), (UINT32 *)&n, NULL) == 15700);

    static const char *const notices[] = { "NotifyIpInterfaceChange", "NotifyUnicastIpAddressChange", "NotifyRouteChange2" };
    HMODULE ip = LoadLibraryA("iphlpapi.dll");
    cancel_t cancel = (cancel_t)(void *)GetProcAddress(ip, "CancelMibChangeNotify2");
    CHECK(cancel);
    for (int i = 0; i < 3 && cancel; i++)
    {
        notify_t notify = (notify_t)(void *)GetProcAddress(ip, notices[i]);
        HANDLE h = NULL;
        printf("%s\n", notices[i]);
        CHECK(notify);
        if (!notify) continue;
        called = 0;
        CHECK(notify(0, told, &called, FALSE, &h) == 0 && h && !called);
        CHECK(cancel(h) == 0);
        CHECK(notify(2, told, &called, TRUE, &h) == 0 && h);
        Sleep(200);
        CHECK(called == 1);
        CHECK(cancel(h) == 0);
    }
end:
    printf("newcalls: %d wrong\n", wrong);
    return wrong;
}
