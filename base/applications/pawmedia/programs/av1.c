/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds dav1d, the AV1 decoder, when it is on this PC
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * FFmpeg expects dav1d's functions to be built in. AV1 is an optional extra (see ../README.md), so these stand-ins pass
 * every call on to the library in the folder for extras. Until Av1_Load has found it, they fail.
 */

#include <windows.h>
#include <shlobj.h>
#include <dav1d/dav1d.h>
#include "extras.h"

#define FUNCTIONS(X) \
    X(TEXT_OUT, dav1d_version, (void), ()) \
    X(int, dav1d_open, (Dav1dContext **c, const Dav1dSettings *s), (c, s)) \
    X(int, dav1d_parse_sequence_header, (Dav1dSequenceHeader *out, const uint8_t *buf, size_t sz), (out, buf, sz)) \
    X(int, dav1d_send_data, (Dav1dContext *c, Dav1dData *in), (c, in)) \
    X(int, dav1d_get_picture, (Dav1dContext *c, Dav1dPicture *out), (c, out)) \
    X(int, dav1d_get_event_flags, (Dav1dContext *c, enum Dav1dEventFlags *flags), (c, flags)) \
    X(int, dav1d_get_frame_delay, (const Dav1dSettings *s), (s)) \
    X(int, dav1d_data_wrap, (Dav1dData *data, const uint8_t *buf, size_t sz, \
      void (*free_callback)(const uint8_t *buf, void *cookie), void *cookie), (data, buf, sz, free_callback, cookie)) \
    X(int, dav1d_data_wrap_user_data, (Dav1dData *data, const uint8_t *user_data, \
      void (*free_callback)(const uint8_t *user_data, void *cookie), void *cookie), (data, user_data, free_callback, cookie)) \
    X(void, dav1d_default_settings, (Dav1dSettings *s), (s)) \
    X(void, dav1d_close, (Dav1dContext **c), (c)) \
    X(void, dav1d_flush, (Dav1dContext *c), (c)) \
    X(void, dav1d_data_unref, (Dav1dData *data), (data)) \
    X(void, dav1d_picture_unref, (Dav1dPicture *p), (p))

/* FFmpeg also tries by itself while it looks at a new file, so without the library each one has to fail in peace */
typedef const char *TEXT_OUT;
#define NOT_HERE_TEXT_OUT ""
#define NOT_HERE_int DAV1D_ERR(ENOSYS)
#define NOT_HERE_void
#define STAND_IN(type, name, params, args) \
    static type (*p_##name) params; \
    type name params { if (p_##name) return p_##name args; return NOT_HERE_##type; }
FUNCTIONS(STAND_IN)

BOOL Extras_Path(LPWSTR path, LPCWSTR file)
{
    static const WCHAR folder[] = L"\\PawOS Extras\\";
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, SHGFP_TYPE_CURRENT, path)) ||
        lstrlenW(path) + lstrlenW(folder) + lstrlenW(file) >= MAX_PATH)
        return FALSE;
    lstrcatW(path, folder);
    lstrcatW(path, file);
    return TRUE;
}

BOOL Av1_Load(void)
{
    static BOOL ready;      /* only the window's thread asks */
    WCHAR path[MAX_PATH];
    HMODULE library;
    unsigned (*api)(void);
    BOOL all = TRUE;

    if (ready)
        return TRUE;
    if (!Extras_Path(path, L"dav1d.dll"))
        return FALSE;
    library = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!library)
        return FALSE;
    api = (void *)GetProcAddress(library, "dav1d_version_api");
    /* another first number means other structures */
    if (!api || api() >> 16 != DAV1D_API_VERSION_MAJOR)
        all = FALSE;
#define FIND(type, name, params, args) if (!(p_##name = (void *)GetProcAddress(library, #name))) all = FALSE;
    FUNCTIONS(FIND)
    if (!all)
    {
        FreeLibrary(library);
        return FALSE;
    }
    ready = TRUE;
    return TRUE;
}
