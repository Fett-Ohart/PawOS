/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Makes smaller copies of pictures (pawpeek.exe /smaller)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The copies go into a folder beside the pictures. Nothing is ever written over.
 */

#include "precomp.h"
#include "picture.h"
#include "shrink.h"

#define WM_STEP     (WM_APP + 1)        /* wParam: how many are through, lParam: how many worked */
#define WM_READY    (WM_APP + 2)

static LPWSTR s_Paths;
static UINT s_Count, s_Size = 1280;
static HWND s_hwnd;
static HANDLE s_hThread;
static volatile LONG s_Stop;
static BOOL s_Finished;
static WCHAR s_Folder[MAX_PATH];        /* the first one, for "Show them" */

static LPWSTR ReadPaths()
{
    HANDLE hRead = GetStdHandle(STD_INPUT_HANDLE);
    SIZE_T size = 0, room = 65536;
    BYTE *data = (BYTE *)malloc(room + 2 * sizeof(WCHAR));
    DWORD got;
    while (data && ReadFile(hRead, data + size, (DWORD)(room - size), &got, NULL) && got)
    {
        size += got;
        if (size == room)
        {
            BYTE *more = (BYTE *)realloc(data, (room *= 2) + 2 * sizeof(WCHAR));
            if (!more)
                free(data);
            data = more;
        }
    }
    if (data)
        ZeroMemory(data + (size & ~1), 2 * sizeof(WCHAR));
    return (LPWSTR)data;
}

static BOOL NewPath(LPCWSTR path, LPCWSTR ending, LPWSTR to)
{
    WCHAR folder[MAX_PATH], sub[64], name[MAX_PATH], file[MAX_PATH + 32];
    LoadStringW(g_hInstance, IDS_SMALL_FOLDER, sub, _countof(sub));
    lstrcpynW(folder, path, _countof(folder));
    PathRemoveFileSpecW(folder);
    if (!PathAppendW(folder, sub))
        return FALSE;
    CreateDirectoryW(folder, NULL);
    lstrcpynW(name, PathFindFileNameW(path), _countof(name));
    PathRemoveExtensionW(name);
    for (INT i = 1; i < 1000; i++)
    {
        if (i == 1)
            StringCchPrintfW(file, _countof(file), L"%s%s", name, ending);
        else
            StringCchPrintfW(file, _countof(file), L"%s (%d)%s", name, i, ending);
        if (lstrlenW(folder) + 1 + lstrlenW(file) >= MAX_PATH || !PathCombineW(to, folder, file))
            return FALSE;
        if (!PathFileExistsW(to))
        {
            if (!s_Folder[0])
                lstrcpynW(s_Folder, folder, _countof(s_Folder));
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL SaveAs(DWORD *bits, INT cx, INT cy, BOOL jpeg, BOOL seeThrough, LPCWSTR to)
{
    static const CLSID idJpeg = { 0x557cf401, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    static const CLSID idPng = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    static const GUID idQuality = { 0x1d5be4b5, 0xfa4a, 0x452d, { 0x9c, 0xdd, 0x5d, 0xb3, 0x51, 0x05, 0xe7, 0xeb } };
    GpBitmap *bitmap = NULL;
    ULONG quality = 88;
    EncoderParameters params;
    params.Count = 1;
    params.Parameter[0].Guid = idQuality;
    params.Parameter[0].NumberOfValues = 1;
    params.Parameter[0].Type = EncoderParameterValueTypeLong;
    params.Parameter[0].Value = &quality;
    if (GdipCreateBitmapFromScan0(cx, cy, cx * 4, seeThrough ? PixelFormat32bppPARGB : PixelFormat32bppRGB, (BYTE *)bits, &bitmap) != Ok)
        return FALSE;
    BOOL done = GdipSaveImageToFile(bitmap, to, jpeg ? &idJpeg : &idPng, jpeg ? &params : NULL) == Ok;
    GdipDisposeImage(bitmap);
    if (!done)
        DeleteFileW(to);
    return done;
}

static BOOL MakeOne(LPCWSTR path)
{
    GpImage *image = NULL;
    UINT w = 0, h = 0, flags = 0;
    WCHAR to[MAX_PATH];
    BOOL done = FALSE, jpeg = IsOneOf(path, L".jpg\0.jpeg\0.tif\0.tiff\0");
    if (GdipLoadImageFromFile(path, &image) != Ok || !image)
        return FALSE;
    TurnUpright(image, path);
    GdipGetImageWidth(image, &w);
    GdipGetImageHeight(image, &h);
    GdipGetImageFlags(image, &flags);
    BitmapData data = { 0 };
    GpRect all(0, 0, w, h);
    if (w && h && GdipBitmapLockBits((GpBitmap *)image, &all, ImageLockModeRead, PixelFormat32bppPARGB, &data) == Ok)
    {
        /* never bigger than it was */
        double f = min(1.0, (double)s_Size / max(w, h));
        INT cx = max(1, (INT)(w * f + 0.5)), cy = max(1, (INT)(h * f + 0.5));
        DWORD *bits = (DWORD *)malloc((SIZE_T)cx * cy * sizeof(DWORD));
        BOOL seeThrough = (flags & ImageFlagsHasAlpha) != 0;
        if (seeThrough)
            jpeg = FALSE;
        if (bits && ShrinkFine((const BYTE *)data.Scan0, data.Stride, w, h, bits, cx, cy) && NewPath(path, jpeg ? L".jpg" : L".png", to))
            done = SaveAs(bits, cx, cy, jpeg, seeThrough, to);
        free(bits);
        GdipBitmapUnlockBits((GpBitmap *)image, &data);
    }
    GdipDisposeImage(image);
    if (done)
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, to, NULL);
    return done;
}

static DWORD WINAPI Work(LPVOID)
{
    UINT through = 0, worked = 0;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    for (LPCWSTR path = s_Paths; *path && !s_Stop; path += wcslen(path) + 1)
    {
        worked += MakeOne(path);
        PostMessageW(s_hwnd, WM_STEP, ++through, worked);
    }
    PostMessageW(s_hwnd, WM_READY, through, worked);
    CoUninitialize();
    return 0;
}

static void SetStatus(HWND hwnd, UINT id, UINT a, UINT b)
{
    WCHAR pattern[200], text[240];
    LoadStringW(g_hInstance, id, pattern, _countof(pattern));
    StringCchPrintfW(text, _countof(text), pattern, a, b);
    SetDlgItemTextW(hwnd, IDC_SMALL_STATUS, text);
}

static void EnableChoice(HWND hwnd, BOOL on)
{
    for (INT id = IDC_SMALL_800; id <= IDC_SMALL_SIZE; id++)
        EnableWindow(GetDlgItem(hwnd, id), on);
}

static INT_PTR CALLBACK SmallerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    static const UINT sizes[] = { 800, 1280, 1920 };
    WCHAR text[64];
    switch (message)
    {
        case WM_INITDIALOG:
            s_hwnd = hwnd;
            CheckRadioButton(hwnd, IDC_SMALL_800, IDC_SMALL_OWN, IDC_SMALL_1280);
            SendDlgItemMessageW(hwnd, IDC_SMALL_SIZE, EM_LIMITTEXT, 5, 0);
            SendDlgItemMessageW(hwnd, IDC_SMALL_BAR, PBM_SETRANGE32, 0, s_Count);
            SetStatus(hwnd, IDS_SMALL_COUNT, s_Count, 0);
            SetForegroundWindow(hwnd);
            SetFocus(GetDlgItem(hwnd, IDC_SMALL_1280));
            return FALSE;

        case WM_STEP:
            SendDlgItemMessageW(hwnd, IDC_SMALL_BAR, PBM_SETPOS, wParam, 0);
            SetStatus(hwnd, IDS_SMALL_WORKING, (UINT)wParam, s_Count);
            return TRUE;

        case WM_READY:
            WaitForSingleObject(s_hThread, INFINITE);
            CloseHandle(s_hThread);
            s_hThread = NULL;
            if (s_Stop)
            {
                EndDialog(hwnd, 0);
                return TRUE;
            }
            SetStatus(hwnd, (UINT)lParam == s_Count ? IDS_SMALL_DONE : IDS_SMALL_SOME, (UINT)lParam, s_Count);
            s_Finished = TRUE;
            LoadStringW(g_hInstance, IDS_SMALL_SHOW, text, _countof(text));
            SetDlgItemTextW(hwnd, IDOK, text);
            EnableWindow(GetDlgItem(hwnd, IDOK), lParam != 0);
            LoadStringW(g_hInstance, IDS_SMALL_CLOSE, text, _countof(text));
            SetDlgItemTextW(hwnd, IDCANCEL, text);
            SendMessageW(hwnd, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hwnd, lParam ? IDOK : IDCANCEL), TRUE);
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_SMALL_SIZE && HIWORD(wParam) == EN_SETFOCUS)
                CheckRadioButton(hwnd, IDC_SMALL_800, IDC_SMALL_OWN, IDC_SMALL_OWN);
            else if (LOWORD(wParam) == IDOK && s_Finished)
            {
                ShellExecuteW(hwnd, NULL, s_Folder, NULL, NULL, SW_SHOWNORMAL);
                EndDialog(hwnd, 0);
            }
            else if (LOWORD(wParam) == IDOK && !s_hThread)
            {
                DWORD id;
                UINT size = GetDlgItemInt(hwnd, IDC_SMALL_SIZE, NULL, FALSE);
                for (INT i = 0; i < 3; i++)
                {
                    if (IsDlgButtonChecked(hwnd, IDC_SMALL_800 + i))
                        size = sizes[i];
                }
                if (size < 16 || size > 20000)
                {
                    MessageBeep(MB_ICONWARNING);
                    SetFocus(GetDlgItem(hwnd, IDC_SMALL_SIZE));
                    return TRUE;
                }
                s_Size = size;
                SetFocus(GetDlgItem(hwnd, IDCANCEL));
                EnableChoice(hwnd, FALSE);
                EnableWindow(GetDlgItem(hwnd, IDOK), FALSE);
                s_hThread = CreateThread(NULL, 0, Work, NULL, 0, &id);
            }
            else if (LOWORD(wParam) == IDCANCEL)
            {
                /* the picture it is working on is finished first */
                if (s_hThread)
                    InterlockedExchange(&s_Stop, TRUE);
                else
                    EndDialog(hwnd, 0);
            }
            return TRUE;
    }
    return FALSE;
}

int Smaller_Run()
{
    s_Paths = ReadPaths();
    if (!s_Paths || !*s_Paths)
        return 1;
    for (LPCWSTR path = s_Paths; *path; path += wcslen(path) + 1)
        s_Count++;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    InitCommonControls();
    ULONG_PTR token;
    GdiplusStartupInput input;
    if (GdiplusStartup(&token, &input, NULL) != Ok)
        return 1;
    DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_SMALLER), NULL, SmallerProc, 0);
    GdiplusShutdown(token);
    return 0;
}
