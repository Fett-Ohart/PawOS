/* filecheck.c DIR : looks into DIR the different ways an updater may, then makes, finds, renames and removes files there */
#include <windows.h>
#include <stdio.h>
static int bad;
static void say(int ok, const char *f, ...) { char b[700]; int n = sprintf(b, "%s ", ok ? "right" : "WRONG"); va_list a; va_start(a, f); vsnprintf(b + n, sizeof b - n, f, a); va_end(a); printf("%s\n", b); fflush(stdout); strcat(b, "\n"); OutputDebugStringA(b); if (!ok) bad++; }
static int count(const WCHAR *p, int ex) { WIN32_FIND_DATAW d; int n = 0; HANDLE h = ex ? FindFirstFileExW(p, ex == 2 ? 1 : 0, &d, FindExSearchNameMatch, NULL, ex == 2 ? 2 : 0) : FindFirstFileW(p, &d);
    if (h == INVALID_HANDLE_VALUE) return -(int)GetLastError(); do n++; while (FindNextFileW(h, &d)); FindClose(h); return n; }
int main(int argc, char **argv)
{
    static const WCHAR *pat[] = { L"%hs\\*", L"%hs\\*.*", L"%hs/*", L"%hs/*.*", L"\\\\?\\%hs\\*", L"\\\\?\\%hs\\*.*", L"\\\\?\\%hs", L"%hs\\\\*" };
    WCHAR p[600], q[600]; char dir[300]; int i, k; HANDLE h; DWORD a;
    if (argc < 2) return 1; sprintf(dir, "%s\\filecheck", argv[1]);
    swprintf(p, 600, L"%hs", dir); say(CreateDirectoryW(p, NULL) || GetLastError() == ERROR_ALREADY_EXISTS, "make a folder: %lu", GetLastError());
    swprintf(p, 600, L"\\\\?\\%hs\\sub", dir); say(CreateDirectoryW(p, NULL) || GetLastError() == ERROR_ALREADY_EXISTS, "make a folder, long form: %lu", GetLastError());
    for (i = 0; i < 40; i++) { swprintf(p, 600, L"\\\\?\\%hs\\sub\\a rather long name %d.dll_", dir, i); h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); a = GetLastError(); if (h == INVALID_HANDLE_VALUE) say(0, "make file %d: %lu", i, a); else CloseHandle(h); }
    for (i = 0; i < 8; i++) for (k = 0; k < 3; k++) { char s[300]; sprintf(s, "%s\\sub", dir); swprintf(p, 600, pat[i], s); int n = count(p, k); say(i == 6 ? n == 1 : n == 42, "find %ls%s: %d", pat[i], k == 2 ? " (Ex, basic, large)" : k ? " (Ex)" : "", n); }
    swprintf(p, 600, L"\\\\?\\%hs\\sub", dir); a = GetFileAttributesW(p); say(a == FILE_ATTRIBUTE_DIRECTORY, "attributes of the folder: %lx", a);
    swprintf(p, 600, L"\\\\?\\%hs\\sub\\a rather long name 1.dll_", dir); swprintf(q, 600, L"\\\\?\\%hs\\a rather long name 1.dll", dir); DeleteFileW(q);
    say(MoveFileExW(p, q, MOVEFILE_REPLACE_EXISTING), "move, long form: %lu", GetLastError()); say(GetFileAttributesW(q) != ~0u, "moved file is there");
    swprintf(p, 600, L"%hs/sub/a rather long name 2.dll_", dir); swprintf(q, 600, L"%hs/a rather long name 2.dll", dir);
    say(MoveFileExW(p, q, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH), "move, forward slashes: %lu", GetLastError()); say(GetFileAttributesW(q) != ~0u, "moved file is there"); DeleteFileW(q);
    swprintf(q, 600, L"%hs\\a rather long name 1.dll", dir); swprintf(p, 600, L"\\\\?\\%hs\\sub\\a rather long name 3.dll_", dir); say(MoveFileExW(p, q, MOVEFILE_REPLACE_EXISTING), "move over an old one: %lu", GetLastError()); DeleteFileW(q);
    for (i = 0; i < 40; i++) { swprintf(p, 600, L"\\\\?\\%hs\\sub\\a rather long name %d.dll_", dir, i); if (i == 1 || i == 2 || i == 3) continue; if (!DeleteFileW(p)) say(0, "delete %d: %lu", i, GetLastError()); }
    swprintf(p, 600, L"\\\\?\\%hs\\sub", dir); say(RemoveDirectoryW(p), "remove the folder, long form: %lu", GetLastError());
    swprintf(p, 600, L"%hs", dir); say(RemoveDirectoryW(p), "remove the folder: %lu", GetLastError());
    { char s[300]; sprintf(s, "filecheck: %d wrong", bad); say(1, s); } return bad;
}
