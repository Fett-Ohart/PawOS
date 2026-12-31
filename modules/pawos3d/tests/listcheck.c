/* listcheck.c DIR LIST ROUNDS : lists every folder named in a Steam ".installed" list, ROUNDS times, and compares size and time of each file */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct { WCHAR n[200]; long long size, time; int seen; } F;
static F *f; static int n, bad;
static void out(const char *s, ...) { char b[900]; va_list a; va_start(a, s); vsnprintf(b, 890, s, a); va_end(a); strcat(b, "\n"); fputs(b, stdout); fflush(stdout); OutputDebugStringA(b); }
static int by(const void *a, const void *b) { return _wcsicmp(((F *)a)->n, ((F *)b)->n); }
int main(int c, char **v)
{
    char l[1000]; FILE *h = fopen(v[2], "rb"); int r, i; F k; if (!h) return 1; f = calloc(20000, sizeof *f);
    while (fgets(l, 1000, h)) { char *p = strchr(l, ','); if (!p) continue; *p = 0; MultiByteToWideChar(CP_UTF8, 0, l, -1, f[n].n, 200); if (sscanf(p + 1, "%lld;%lld", &f[n].size, &f[n].time) == 2) n++; }
    fclose(h); qsort(f, n, sizeof *f, by); out("listcheck: %d names", n);
    for (r = 0; r < atoi(v[3]); r++) { int files = 0, wrong = 0; for (i = 0; i < n; i++) f[i].seen = 0;
        for (i = -1; i < n; i++) { WCHAR p[600]; WIN32_FIND_DATAW d; HANDLE x; if (i >= 0 && f[i].size != -1) continue;
            swprintf(p, 600, L"\\\\?\\%hs\\%ls*", v[1], i < 0 ? L"" : f[i].n); x = FindFirstFileExW(p, 1, &d, 0, NULL, 2); if (x == INVALID_HANDLE_VALUE) { out("can't list %ls: %lu", p, GetLastError()); continue; }
            do { F *g; long long t = ((((long long)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime) - 116444736000000000ll) / 10000000; if (d.dwFileAttributes & 16) continue;
                swprintf(k.n, 200, L"%ls%ls", i < 0 ? L"" : f[i].n, d.cFileName); g = bsearch(&k, f, n, sizeof *f, by); if (!g) continue; g->seen++; files++;
                if (g->size != d.nFileSizeLow || g->time != t) { wrong++; if (bad++ < 40) out("WRONG %ls: size %lu time %lld, list says %lld %lld", k.n, d.nFileSizeLow, t, g->size, g->time); } } while (FindNextFileW(x, &d)); FindClose(x); }
        for (i = 0; i < n; i++) if (f[i].size != -1 && !f[i].seen) { wrong++; if (bad++ < 40) out("WRONG %ls: not in its folder's listing", f[i].n); }
        out("listcheck round %d: %d files, %d wrong", r, files, wrong); }
    return bad;
}
