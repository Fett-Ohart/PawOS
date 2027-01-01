/*
 * PROJECT:     PawOS, libavif
 * LICENSE:     BSD-2-Clause, like the rest of libavif
 * PURPOSE:     Uses the decoders from the folder "PawOS Extras", if the user chose to have them
 */

#include <windows.h>

#include "dav1d/dav1d.h"
#include "pawos_extras.h"

#ifndef _countof
#define _countof(a) (sizeof(a) / sizeof((a)[0]))
#endif

#ifdef _WIN64
#define EXTRAS_FOLDER L"\\PawOS Extras\\"
#else
#define EXTRAS_FOLDER L"\\PawOS Extras\\x86\\"
#endif

/* Only administrators can write to the folder. Its place comes from the registry, because anybody can change
 * the environment of a program they start, and this code runs in programs with administrator rights, too. */
static HMODULE LoadExtra(const WCHAR * name)
{
    WCHAR path[MAX_PATH];
    DWORD type, size = sizeof(path) - 64 * sizeof(WCHAR);
    LONG error;
    HMODULE module;
    UINT mode;
    HKEY key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key))
        return NULL;
    error = RegQueryValueExW(key, L"ProgramFilesDir", NULL, &type, (BYTE *)path, &size);
    RegCloseKey(key);
    if (error || (type != REG_SZ) || (size < 4 * sizeof(WCHAR)))
        return NULL;
    path[size / sizeof(WCHAR)] = 0;
    if ((path[1] != L':') || (path[2] != L'\\'))
        return NULL;

    lstrcatW(path, EXTRAS_FOLDER);
    lstrcatW(path, name);

    /* the whole path, and the DLLs it needs come from the same folder */
    mode = SetErrorMode(SEM_FAILCRITICALERRORS);
    module = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    SetErrorMode(mode);
    return module;
}

/* All or nothing. Two threads at once do the same work twice, with the same result. */
static int LoadFunctions(const WCHAR * dll, const char * const * names, FARPROC * functions, unsigned int count, LONG * ready,
                         int (*check)(HMODULE))
{
    FARPROC found[32];
    unsigned int i;
    HMODULE module;

    if (InterlockedCompareExchange(ready, 0, 0))
        return TRUE;

    module = LoadExtra(dll);
    if (!module)
        return FALSE;

    if (check && !check(module))
    {
        FreeLibrary(module);
        return FALSE;
    }
    for (i = 0; i < count; i++)
    {
        found[i] = GetProcAddress(module, names[i]);
        if (!found[i])
        {
            FreeLibrary(module);
            return FALSE;
        }
    }
    for (i = 0; i < count; i++)
        functions[i] = found[i];
    InterlockedExchange(ready, 1);
    return TRUE;
}

/* libde265 (HEVC) */

DE265_FUNCTIONS g_De265;
static LONG g_De265Ready;

/* in the order of DE265_FUNCTIONS */
static const char * const de265_names[] =
{
    "de265_new_decoder",
    "de265_free_decoder",
    "de265_reset",
    "de265_push_NAL",
    "de265_flush_data",
    "de265_decode",
    "de265_get_warning",
    "de265_peek_next_picture",
    "de265_release_next_picture",
    "de265_get_image_width",
    "de265_get_image_height",
    "de265_get_chroma_format",
    "de265_get_bits_per_pixel",
    "de265_get_image_plane",
    "de265_get_image_full_range_flag",
    "de265_get_image_colour_primaries",
    "de265_get_image_transfer_characteristics",
    "de265_get_image_matrix_coefficients",
};

typedef char check_de265_names[(sizeof(DE265_FUNCTIONS) == _countof(de265_names) * sizeof(FARPROC)) ? 1 : -1];

int PawExtras_HaveDe265(void)
{
    return LoadFunctions(L"libde265-0.dll", de265_names, (FARPROC *)&g_De265, _countof(de265_names), &g_De265Ready, NULL);
}

/* dav1d (AV1). codec_dav1d.c calls the functions by their names, so here they are. */

static struct
{
    const char * (__cdecl * version)(void);
    void (__cdecl * default_settings)(Dav1dSettings *);
    int (__cdecl * open)(Dav1dContext **, const Dav1dSettings *);
    void (__cdecl * close)(Dav1dContext **);
    int (__cdecl * send_data)(Dav1dContext *, Dav1dData *);
    int (__cdecl * get_picture)(Dav1dContext *, Dav1dPicture *);
    void (__cdecl * picture_unref)(Dav1dPicture *);
    int (__cdecl * data_wrap)(Dav1dData *, const uint8_t *, size_t, void (*)(const uint8_t *, void *), void *);
    void (__cdecl * data_unref)(Dav1dData *);
} g_Dav1d;
static LONG g_Dav1dReady;

static const char * const dav1d_names[] =
{
    "dav1d_version",
    "dav1d_default_settings",
    "dav1d_open",
    "dav1d_close",
    "dav1d_send_data",
    "dav1d_get_picture",
    "dav1d_picture_unref",
    "dav1d_data_wrap",
    "dav1d_data_unref",
};

typedef char check_dav1d_names[(sizeof(g_Dav1d) == _countof(dav1d_names) * sizeof(FARPROC)) ? 1 : -1];

/* Its structures only stay the same within one main version */
static int CheckDav1d(HMODULE module)
{
    unsigned (__cdecl * version)(void) = (void *)GetProcAddress(module, "dav1d_version_api");
    return version && (DAV1D_API_MAJOR(version()) == DAV1D_API_VERSION_MAJOR);
}

int PawExtras_HaveDav1d(void)
{
    return LoadFunctions(L"dav1d.dll", dav1d_names, (FARPROC *)&g_Dav1d, _countof(dav1d_names), &g_Dav1dReady, CheckDav1d);
}

const char * dav1d_version(void) { return g_Dav1dReady ? g_Dav1d.version() : ""; }
void dav1d_default_settings(Dav1dSettings * s)
{
    if (PawExtras_HaveDav1d())
        g_Dav1d.default_settings(s);
    else
        ZeroMemory(s, sizeof(*s));
}
int dav1d_open(Dav1dContext ** c, const Dav1dSettings * s) { return PawExtras_HaveDav1d() ? g_Dav1d.open(c, s) : -1; }
/* these are only called with what dav1d_open has made */
void dav1d_close(Dav1dContext ** c) { g_Dav1d.close(c); }
int dav1d_send_data(Dav1dContext * c, Dav1dData * d) { return g_Dav1d.send_data(c, d); }
int dav1d_get_picture(Dav1dContext * c, Dav1dPicture * p) { return g_Dav1d.get_picture(c, p); }
void dav1d_picture_unref(Dav1dPicture * p) { g_Dav1d.picture_unref(p); }
int dav1d_data_wrap(Dav1dData * d, const uint8_t * p, size_t n, void (*f)(const uint8_t *, void *), void * u)
{
    return g_Dav1d.data_wrap(d, p, n, f, u);
}
void dav1d_data_unref(Dav1dData * d) { g_Dav1d.data_unref(d); }
