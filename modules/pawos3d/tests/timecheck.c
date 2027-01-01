/* timecheck.c DIR : asks for size and time of every file under DIR in five ways and says where the answers differ */
#include <windows.h>
#include <stdio.h>
static int bad, files;
static void out(const char *f, ...) { char b[900]; va_list a; va_start(a, f); vsnprintf(b, 890, f, a); va_end(a); strcat(b, "\n"); fputs(b, stdout); fflush(stdout); OutputDebugStringA(b); }
static ULONGLONG u(FILETIME t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }
static void cmp(const WCHAR *p, const char *how, ULONGLONG t, ULONGLONG s, ULONGLONG t0, ULONGLONG s0) { if (t != t0 || s != s0) { if (bad++ < 40) out("WRONG %ls %s: time %llx size %llu, folder says %llx %llu", p, how, t, s, t0, s0); } }
static void dir(const WCHAR *d)
{
    WCHAR p[1000]; WIN32_FIND_DATAW f, g; HANDLE h, x; swprintf(p, 1000, L"%ls\\*", d);
    h = FindFirstFileExW(p, 1, &f, 0, NULL, 2); if (h == INVALID_HANDLE_VALUE) return;
    do {
        ULONGLONG t = u(f.ftLastWriteTime), s = ((ULONGLONG)f.nFileSizeHigh << 32) | f.nFileSizeLow; WIN32_FILE_ATTRIBUTE_DATA a; BY_HANDLE_FILE_INFORMATION i; FILE_BASIC_INFO b; FILE_STANDARD_INFO c; FILETIME w;
        if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
        swprintf(p, 1000, L"%ls\\%ls", d, f.cFileName); if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { dir(p); continue; }
        files++;
        x = FindFirstFileW(p, &g); if (x == INVALID_HANDLE_VALUE) cmp(p, "find it alone", 0, 0, t, s); else { cmp(p, "find it alone", u(g.ftLastWriteTime), g.nFileSizeLow, t, s); FindClose(x); }
        if (!GetFileAttributesExW(p, 0, &a)) cmp(p, "attributes", 0, GetLastError(), t, s); else cmp(p, "attributes", u(a.ftLastWriteTime), a.nFileSizeLow, t, s);
        x = CreateFileW(p, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL); if (x == INVALID_HANDLE_VALUE) { cmp(p, "open", 0, GetLastError(), t, s); continue; }
        if (!GetFileInformationByHandle(x, &i)) cmp(p, "opened", 0, GetLastError(), t, s); else cmp(p, "opened", u(i.ftLastWriteTime), i.nFileSizeLow, t, s);
        if (!GetFileTime(x, 0, 0, &w)) cmp(p, "file time", 0, GetLastError(), t, s); else cmp(p, "file time", u(w), s, t, s);
        if (!GetFileInformationByHandleEx(x, FileBasicInfo, &b, sizeof b) || !GetFileInformationByHandleEx(x, FileStandardInfo, &c, sizeof c)) cmp(p, "opened, Ex", 0, GetLastError(), t, s); else cmp(p, "opened, Ex", b.LastWriteTime.QuadPart, c.EndOfFile.QuadPart, t, s);
        CloseHandle(x);
    } while (FindNextFileW(h, &f)); FindClose(h);
}
int main(int n, char **v) { WCHAR w[600]; TIME_ZONE_INFORMATION z; DWORD k = GetTimeZoneInformation(&z); out("time zone %lu bias %ld '%ls' %ld", k, z.Bias, z.StandardName, z.DaylightBias); swprintf(w, 600, L"%hs", n > 1 ? v[1] : "."); dir(w); out("timecheck: %d files, %d wrong", files, bad); return bad; }
