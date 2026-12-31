/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The peek window: shows what is in a file without opening it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * It never takes the keyboard, so the arrow keys keep moving through the folder below it (dll/win32/shell32/PawPeek.cpp
 * sends it the next file). It is a program of its own because files can be broken: if one trips it, no folder window
 * goes down with it. It only reads files, never runs or changes them, and ends by itself when it isn't used.
 */

#include "precomp.h"
#include <gdiplus.h>
#include <reactos/pawkit.h>
#include "canvas.h"

using namespace Gdiplus;
using namespace Gdiplus::DllExports;

#define MARGIN      14
#define CY_HEADER   54
#define PAD         14
#define TIMER_WATCH 1
#define IDLE_MS     60000
#define MAX_TEXT    (256 * 1024)
#define MAX_NAMES   14
#define WM_LOADED   (WM_APP + 100)

HINSTANCE g_hInstance;

/* What the loading thread found out. It belongs to one side at a time, so it needs no lock */
struct CLoaded
{
    LONG Turn;
    INT cx, cy;                     /* the room there is */
    WCHAR Path[MAX_PATH * 2];
    WCHAR Side[128];                /* size, or how big the picture is */
    WCHAR Type[128], Date[128], About[256], Maker[256];
    HBITMAP Picture;
    INT cxPicture, cyPicture;
    BOOL SeeThrough;
    LPWSTR Text;
    DWORD Files, Folders;
    INT cNames;
    BOOL IsFolder;
    WCHAR Names[MAX_NAMES][128];
    INT NameIcons[MAX_NAMES];

    CLoaded() { ZeroMemory(this, sizeof(*this)); }
    ~CLoaded()
    {
        if (Picture)
            DeleteObject(Picture);
        free(Text);
    }
};

static HWND s_hwnd, s_hwndOwner;
static CCanvas s_Canvas;
static CLoaded *s_File;
static CPic s_Icon, s_BigIcon, s_Small[MAX_NAMES];
static WCHAR s_Path[MAX_PATH * 2];
static volatile LONG s_Turn;
static INT s_Scroll, s_ScrollMax;
static DWORD s_HiddenAt;
static HFONT s_Mono;
static BOOL s_CloseHot;

/***** loading, on its own thread *****/

static BOOL IsOneOf(LPCWSTR path, LPCWSTR list)
{
    LPCWSTR ext = PathFindExtensionW(path);
    INT length = lstrlenW(ext);
    for (LPCWSTR p = length > 1 ? list : L""; *p; p += lstrlenW(p) + 1)
    {
        if (!lstrcmpiW(p, ext))
            return TRUE;
    }
    return FALSE;
}

/* Finds the orientation in the notes a camera puts at the start of a JPEG: 1 (as it is) to 8 */
static WORD WhichWayUp(LPCWSTR path)
{
    const DWORD size = 128 * 1024;
    WORD way = 1;
    DWORD got = 0;
    HANDLE hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return way;
    BYTE *raw = (BYTE *)malloc(size);
    if (!raw || !ReadFile(hFile, raw, size, &got, NULL))
        got = 0;
    CloseHandle(hFile);
    for (DWORD at = 2; at + 4 < got && raw[at] == 0xFF && raw[at + 1] != 0xDA;)
    {
        DWORD length = (raw[at + 2] << 8) | raw[at + 3], end = at + 2 + length;
        const BYTE *tiff = raw + at + 10;
        if (length < 2 || end > got)
            break;
        if (raw[at + 1] == 0xE1 && length > 24 && !memcmp(raw + at + 4, "Exif\0", 6))
        {
            BOOL big = tiff[0] == 'M';
            DWORD room = end - (at + 10);
            #define GET16(p) (big ? ((p)[0] << 8) | (p)[1] : ((p)[1] << 8) | (p)[0])
            DWORD dir = big ? (tiff[4] << 24) | (tiff[5] << 16) | (tiff[6] << 8) | tiff[7]
                            : (tiff[7] << 24) | (tiff[6] << 16) | (tiff[5] << 8) | tiff[4];
            if (dir < room - 2)
            {
                DWORD count = GET16(tiff + dir);
                for (DWORD i = 0; i < count && dir + 2 + (i + 1) * 12 <= room; i++)
                {
                    const BYTE *entry = tiff + dir + 2 + i * 12;
                    if (GET16(entry) == 0x0112)
                        way = (WORD)GET16(entry + 8);
                }
            }
            #undef GET16
            break;
        }
        at = end;
    }
    free(raw);
    return way >= 1 && way <= 8 ? way : 1;
}

/* Makes a big picture smaller with every pixel weighed in. GDI+ only looks at a few of them, which makes photos crawl */
static BOOL Shrink(GpImage *image, UINT w, UINT h, DWORD *bits, INT cx, INT cy)
{
    BitmapData data = { 0 };
    GpRect all(0, 0, w, h);
    if (GdipBitmapLockBits((GpBitmap *)image, &all, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok)
        return FALSE;
    DWORD *sums = (DWORD *)malloc(cx * 5 * sizeof(DWORD));
    INT *column = (INT *)malloc(w * sizeof(INT));
    if (sums && column)
    {
        for (UINT x = 0; x < w; x++)
            column[x] = (INT)((ULONGLONG)x * cx / w) * 5;
        for (INT y = 0; y < cy; y++)
        {
            UINT from = (UINT)((ULONGLONG)y * h / cy), to = max(from + 1, (UINT)((ULONGLONG)(y + 1) * h / cy));
            /* very big pictures: at most 8 rows for each new one, so the sums can't overflow and it stays quick */
            UINT step = max(1u, (to - from) / 8);
            ZeroMemory(sums, cx * 5 * sizeof(DWORD));
            for (UINT j = from; j < to; j += step)
            {
                const DWORD *line = (const DWORD *)((const BYTE *)data.Scan0 + (INT_PTR)j * data.Stride);
                for (UINT x = 0; x < w; x++)
                {
                    DWORD c = line[x], *sum = sums + column[x];
                    sum[0] += c & 255;
                    sum[1] += (c >> 8) & 255;
                    sum[2] += (c >> 16) & 255;
                    sum[3] += c >> 24;
                    sum[4]++;
                }
            }
            for (INT x = 0; x < cx; x++)
            {
                const DWORD *sum = sums + x * 5;
                DWORD n = max(1u, sum[4]);
                bits[y * cx + x] = ((sum[3] / n) << 24) | ((sum[2] / n) << 16) | ((sum[1] / n) << 8) | (sum[0] / n);
            }
        }
    }
    BOOL done = sums && column;
    free(sums);
    free(column);
    GdipBitmapUnlockBits((GpBitmap *)image, &data);
    return done;
}

static void LoadPicture(CLoaded *file)
{
    GpImage *image = NULL;
    if (GdipLoadImageFromFile(file->Path, &image) != Ok || !image)
        return;
    UINT w = 0, h = 0, flags = 0;
    /* phones say which way is up instead of turning the picture */
    static const RotateFlipType turns[] = { RotateNoneFlipNone, RotateNoneFlipX, Rotate180FlipNone, Rotate180FlipX,
                                            Rotate90FlipX, Rotate90FlipNone, Rotate270FlipX, Rotate270FlipNone };
    WORD way = IsOneOf(file->Path, L".jpg\0.jpeg\0.jpe\0.jfif\0") ? WhichWayUp(file->Path) : 1;
    if (way > 1)
        GdipImageRotateFlip(image, turns[way - 1]);
    GdipGetImageWidth(image, &w);
    GdipGetImageHeight(image, &h);
    GdipGetImageFlags(image, &flags);
    if (w && h)
    {
        /* small pictures stay as they are, tiny ones get a little bigger */
        double f = min(1.0, min((double)file->cx / w, (double)file->cy / h));
        while (f >= 1 && w * f * 2 <= 128 && h * f * 2 <= 128)
            f *= 2;
        INT cx = max(1, (INT)(w * f + 0.5)), cy = max(1, (INT)(h * f + 0.5));
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
        DWORD *bits = NULL;
        HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        GpBitmap *target = NULL;
        GpGraphics *graphics = NULL;
        ImageType type = ImageTypeUnknown;
        GdipGetImageType(image, &type);
        BOOL done = hbm && f < 1 && type == ImageTypeBitmap && Shrink(image, w, h, bits, cx, cy);
        if (hbm && !done && GdipCreateBitmapFromScan0(cx, cy, cx * 4, PixelFormat32bppPARGB, (BYTE *)bits, &target) == Ok &&
            GdipGetImageGraphicsContext(target, &graphics) == Ok)
        {
            GdipSetInterpolationMode(graphics, f > 1 ? InterpolationModeNearestNeighbor : InterpolationModeBilinear);
            GdipSetPixelOffsetMode(graphics, PixelOffsetModeHalf);
            done = GdipDrawImageRectI(graphics, image, 0, 0, cx, cy) == Ok;
        }
        if (done)
        {
            file->Picture = hbm;
            file->cxPicture = cx;
            file->cyPicture = cy;
            file->SeeThrough = (flags & ImageFlagsHasAlpha) != 0;
            hbm = NULL;
            WCHAR length[64];
            lstrcpynW(length, file->Side, _countof(length));
            StringCchPrintfW(file->Side, _countof(file->Side), L"%u x %u, %s", w, h, length);
        }
        if (graphics)
            GdipDeleteGraphics(graphics);
        if (target)
            GdipDisposeImage(target);
        if (hbm)
            DeleteObject(hbm);
    }
    GdipDisposeImage(image);
}

static void LoadText(CLoaded *file)
{
    HANDLE hFile = CreateFileW(file->Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    BYTE *raw = (BYTE *)malloc(MAX_TEXT + 2);
    DWORD got = 0;
    if (!raw || !ReadFile(hFile, raw, MAX_TEXT, &got, NULL))
        got = 0;
    CloseHandle(hFile);
    if (got)
    {
        LPWSTR text = (LPWSTR)malloc((MAX_TEXT + 1) * sizeof(WCHAR));
        INT length = 0;
        if (text && got >= 2 && ((raw[0] == 0xFF && raw[1] == 0xFE) || (raw[0] == 0xFE && raw[1] == 0xFF)))
        {
            length = got / 2 - 1;
            for (INT i = 0; i < length; i++)
                text[i] = raw[0] == 0xFF ? raw[2 * i + 2] | (raw[2 * i + 3] << 8) : raw[2 * i + 3] | (raw[2 * i + 2] << 8);
        }
        else if (text)
        {
            /* a zero, or a crowd of control letters, means it isn't text */
            DWORD odd = 0;
            for (DWORD i = 0; i < got && i < 8192; i++)
            {
                if (!raw[i])
                    odd += 8192;
                else if (raw[i] < 32 && raw[i] != '\n' && raw[i] != '\r' && raw[i] != '\t' && raw[i] != 27 && raw[i] != 12)
                    odd++;
            }
            if (odd <= min(got, 8192u) / 50)
            {
                DWORD skip = got >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF ? 3 : 0;
                DWORD use = got - skip;
                /* don't stop in the middle of a letter */
                while (got == MAX_TEXT && use > MAX_TEXT - 8 && (raw[skip + use - 1] & 0x80))
                    use--;
                length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCSTR)raw + skip, use, text, MAX_TEXT);
                if (!length)
                    length = MultiByteToWideChar(CP_ACP, 0, (LPCSTR)raw + skip, use, text, MAX_TEXT);
            }
        }
        if (length > 0)
        {
            text[length] = 0;
            file->Text = text;
        }
        else
        {
            free(text);
        }
    }
    free(raw);
}

static void LoadFolder(CLoaded *file)
{
    WCHAR path[MAX_PATH * 2];
    WIN32_FIND_DATAW fd;
    file->IsFolder = TRUE;
    lstrcpynW(path, file->Path, _countof(path) - 4);
    INT length = lstrlenW(path);
    if (length && path[length - 1] != L'\\')
        path[length++] = L'\\';
    lstrcpyW(path + length, L"*");
    HANDLE hFind = FindFirstFileW(path, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!lstrcmpW(fd.cFileName, L".") || !lstrcmpW(fd.cFileName, L"..") || (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            file->Folders++;
        else
            file->Files++;
        if (file->cNames < MAX_NAMES)
        {
            SHFILEINFOW sfi = { 0 };
            lstrcpynW(file->Names[file->cNames], fd.cFileName, 128);
            SHGetFileInfoW(fd.cFileName, fd.dwFileAttributes, &sfi, sizeof(sfi),
                           SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
            file->NameIcons[file->cNames++] = sfi.iIcon;
        }
    } while (file->Turn == s_Turn && FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

/* What a program says about itself */
static void LoadVersion(CLoaded *file)
{
    DWORD zero, size = GetFileVersionInfoSizeW(file->Path, &zero);
    BYTE *data = size ? (BYTE *)malloc(size) : NULL;
    if (data && GetFileVersionInfoW(file->Path, 0, size, data))
    {
        WORD *lang;
        UINT length;
        if (VerQueryValueW(data, L"\\VarFileInfo\\Translation", (LPVOID *)&lang, &length) && length >= 4)
        {
            static const WCHAR *names[] = { L"FileDescription", L"CompanyName" };
            for (INT i = 0; i < 2; i++)
            {
                WCHAR query[64];
                LPWSTR value;
                StringCchPrintfW(query, _countof(query), L"\\StringFileInfo\\%04x%04x\\%s", lang[0], lang[1], names[i]);
                if (VerQueryValueW(data, query, (LPVOID *)&value, &length) && length)
                    lstrcpynW(i ? file->Maker : file->About, value, 256);
            }
        }
    }
    free(data);
}

static DWORD WINAPI LoadThread(LPVOID param)
{
    CLoaded *file = (CLoaded *)param;
    /* quick arrow presses: only the file they stop at gets loaded */
    Sleep(60);
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (file->Turn == s_Turn && GetFileAttributesExW(file->Path, GetFileExInfoStandard, &fad))
    {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        SHFILEINFOW sfi = { 0 };
        FILETIME ft;
        SYSTEMTIME st;
        SHGetFileInfoW(file->Path, fad.dwFileAttributes, &sfi, sizeof(sfi), SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES);
        lstrcpynW(file->Type, sfi.szTypeName, _countof(file->Type));
        if ((fad.ftLastWriteTime.dwLowDateTime || fad.ftLastWriteTime.dwHighDateTime) &&
            FileTimeToLocalFileTime(&fad.ftLastWriteTime, &ft) && FileTimeToSystemTime(&ft, &st))
        {
            WCHAR date[64] = L"", time[32] = L"", pattern[64];
            GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &st, NULL, date, _countof(date));
            GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, time, _countof(time));
            LoadStringW(g_hInstance, IDS_PEEK_CHANGED, pattern, _countof(pattern));
            StringCchPrintfW(file->Date, _countof(file->Date), pattern, date, time);
        }
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            LoadFolder(file);
        }
        else
        {
            StrFormatByteSizeW(((LONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow, file->Side, _countof(file->Side));
            if (IsOneOf(file->Path, L".jpg\0.jpeg\0.jpe\0.jfif\0.png\0.gif\0.bmp\0.dib\0.tif\0.tiff\0.wmf\0.emf\0"))
                LoadPicture(file);
            else if (IsOneOf(file->Path, L".exe\0.dll\0.scr\0.cpl\0.sys\0.ocx\0"))
                LoadVersion(file);
            else if (!IsOneOf(file->Path, L".zip\0.7z\0.rar\0.cab\0.iso\0.lnk\0.mp3\0.ogg\0.wav\0.flac\0.mp4\0.avi\0.mkv\0"))
                LoadText(file);
        }
        CoUninitialize();
    }
    if (file->Turn != s_Turn || !PostMessageW(s_hwnd, WM_LOADED, 0, (LPARAM)file))
        delete file;
    return 0;
}

/***** drawing *****/

static RECT BodyRect()
{
    CCanvas &c = s_Canvas;
    RECT rc = { c.S(MARGIN + PAD), c.S(MARGIN + CY_HEADER), c.cx - c.S(MARGIN + PAD), c.cy - c.S(MARGIN + PAD) };
    return rc;
}

static RECT CloseRect()
{
    CCanvas &c = s_Canvas;
    RECT rc = { c.cx - c.S(MARGIN + 38), c.S(MARGIN + 13), c.cx - c.S(MARGIN + 12), c.S(MARGIN + 39) };
    return rc;
}

static void DrawText_(const RECT &body)
{
    CCanvas &c = s_Canvas;
    RECT in = body;
    c.Plate(body, c.S(9), c.Field(), c.Field(), 256, c.Sub, 70);
    InflateRect(&in, -c.S(12), -c.S(10));
    HGDIOBJ old = SelectObject(c.hdc, s_Mono);
    RECT size = { 0, 0, in.right - in.left - c.S(6), 0 };
    UINT flags = DT_NOPREFIX | DT_WORDBREAK | DT_EDITCONTROL | DT_EXPANDTABS;
    if (s_ScrollMax < 0)
    {
        DrawTextW(c.hdc, s_File->Text, -1, &size, flags | DT_CALCRECT);
        s_ScrollMax = max(0, (INT)(size.bottom - (in.bottom - in.top)));
    }
    s_Scroll = max(0, min(s_Scroll, s_ScrollMax));
    HRGN clip = CreateRectRgnIndirect(&in);
    SelectClipRgn(c.hdc, clip);
    SetTextColor(c.hdc, c.Words);
    SetBkMode(c.hdc, TRANSPARENT);
    RECT rc = { in.left, in.top - s_Scroll, in.right - c.S(6), in.bottom };
    DrawTextW(c.hdc, s_File->Text, -1, &rc, flags);
    SelectClipRgn(c.hdc, NULL);
    DeleteObject(clip);
    SelectObject(c.hdc, old);
    GdiFlush();
    if (s_ScrollMax)
    {
        INT height = in.bottom - in.top, length = max(c.S(24), MulDiv(height, height, height + s_ScrollMax));
        INT at = in.top + MulDiv(height - length, s_Scroll, s_ScrollMax);
        RECT bar = { body.right - c.S(10), at, body.right - c.S(5), at + length };
        c.Plate(bar, c.S(2), c.Sub, c.Sub, 150, 0, 0);
    }
}

static void DrawPicture(const RECT &body)
{
    CCanvas &c = s_Canvas;
    INT x = (body.left + body.right - s_File->cxPicture) / 2, y = (body.top + body.bottom - s_File->cyPicture) / 2;
    RECT rc = { x, y, x + s_File->cxPicture, y + s_File->cyPicture };
    if (s_File->SeeThrough)
    {
        /* a quiet chessboard shows where it is see-through */
        INT size = c.S(8);
        for (INT j = 0; j * size < s_File->cyPicture; j++)
        {
            for (INT i = 0; i * size < s_File->cxPicture; i++)
            {
                RECT box = { x + i * size, y + j * size, min(rc.right, x + (i + 1) * size), min(rc.bottom, y + (j + 1) * size) };
                COLORREF cr = Mix(c.Page, c.Words, (i + j) & 1 ? 70 : 40);
                c.Plate(box, 0, cr, cr, 256, 0, 0);
            }
        }
    }
    GdiFlush();
    HDC hdc = CreateCompatibleDC(c.hdc);
    HGDIOBJ old = SelectObject(hdc, s_File->Picture);
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    if (s_File->SeeThrough)
        GdiAlphaBlend(c.hdc, x, y, s_File->cxPicture, s_File->cyPicture, hdc, 0, 0, s_File->cxPicture, s_File->cyPicture, blend);
    else
        BitBlt(c.hdc, x, y, s_File->cxPicture, s_File->cyPicture, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, old);
    DeleteDC(hdc);
    GdiFlush();
}

static void DrawFolder(const RECT &body)
{
    CCanvas &c = s_Canvas;
    INT row = c.S(28), fit = min(s_File->cNames, (INT)(body.bottom - body.top - c.S(20)) / row);
    DWORD all = s_File->Files + s_File->Folders;
    WCHAR text[128], pattern[128];
    c.Plate(body, c.S(9), c.Field(), c.Field(), 256, c.Sub, 70);
    if (fit < (INT)all)
        fit = max(0, min(fit, (INT)(body.bottom - body.top - c.S(20)) / row - 1));
    HIMAGELIST himl = NULL;
    SHFILEINFOW sfi;
    for (INT i = 0; i < fit; i++)
    {
        RECT rc = { body.left + c.S(12), body.top + c.S(10) + i * row, body.right - c.S(12), body.top + c.S(10) + (i + 1) * row };
        if (s_Small[i].cx != c.S(16))
        {
            if (!himl)
                himl = (HIMAGELIST)SHGetFileInfoW(L"x", 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
            HICON hIcon = himl ? ImageList_GetIcon(himl, s_File->NameIcons[i], ILD_NORMAL) : NULL;
            if (hIcon)
            {
                s_Small[i].FromIcon(hIcon, c.S(16));
                DestroyIcon(hIcon);
            }
        }
        c.Picture(s_Small[i], rc.left, rc.top + (row - c.S(16)) / 2);
        rc.left += c.S(26);
        c.Text(c.Font, c.Words, s_File->Names[i], rc);
    }
    RECT rc = { body.left + c.S(12), body.top + c.S(10) + fit * row, body.right - c.S(12), body.top + c.S(10) + (fit + 1) * row };
    if (!all)
    {
        LoadStringW(g_hInstance, IDS_PEEK_EMPTY, text, _countof(text));
        c.Text(c.Font, c.Sub, text, body, DT_CENTER);
    }
    else if (fit < (INT)all)
    {
        LoadStringW(g_hInstance, IDS_PEEK_MORE, pattern, _countof(pattern));
        StringCchPrintfW(text, _countof(text), pattern, all - fit);
        c.Text(c.Font, c.Sub, text, rc);
    }
}

/* Files that can't be shown: what there is to know about them */
static void DrawFacts(const RECT &body)
{
    CCanvas &c = s_Canvas;
    INT size = c.S(64), y = (body.top + body.bottom) / 2 - c.S(110);
    c.Picture(s_BigIcon, (body.left + body.right - size) / 2, y);
    y += size + c.S(14);
    LPCWSTR lines[] = { s_File->About, s_File->Type, s_File->Maker, s_File->Side, s_File->Date };
    for (INT i = 0; i < (INT)_countof(lines); i++)
    {
        if (!lines[i][0])
            continue;
        RECT rc = { body.left, y, body.right, y + c.S(24) };
        c.Text(i ? c.Font : c.Bold, i ? c.Sub : c.Words, lines[i], rc, DT_CENTER);
        y += c.S(24);
    }
}

static void Draw()
{
    CCanvas &c = s_Canvas;
    c.Clear();
    c.Picture(s_Icon, c.S(MARGIN + PAD), c.S(MARGIN + 11));
    INT side = s_File && s_File->Side[0] ? c.Width(c.Small, s_File->Side) + c.S(16) : 0;
    RECT rcSide = { c.cx - c.S(MARGIN + 50) - side, c.S(MARGIN), c.cx - c.S(MARGIN + 50), c.S(MARGIN + CY_HEADER) };
    RECT rcName = { c.S(MARGIN + PAD + 42), c.S(MARGIN), rcSide.left, c.S(MARGIN + CY_HEADER) };
    LPCWSTR name = PathFindFileNameW(s_Path);
    c.Text(c.Bold, c.Words, *name ? name : s_Path, rcName);
    if (side)
        c.Text(c.Small, c.Sub, s_File->Side, rcSide, DT_RIGHT);

    RECT close = CloseRect();
    float u = c.Dpi / 96.0f, x = (close.left + close.right) / 2.0f, y = (close.top + close.bottom) / 2.0f;
    c.Plate(close, c.S(7), c.Words, c.Words, s_CloseHot ? 60 : 20, c.Sub, s_CloseHot ? 220 : 90);
    c.Line(x - 4 * u, y - 4 * u, x + 4 * u, y + 4 * u, 1.7f * u, c.Words);
    c.Line(x + 4 * u, y - 4 * u, x - 4 * u, y + 4 * u, 1.7f * u, c.Words);

    RECT body = BodyRect();
    if (!s_File)
        return;
    if (s_File->Picture)
        DrawPicture(body);
    else if (s_File->Text)
        DrawText_(body);
    else if (s_File->IsFolder)
        DrawFolder(body);
    else
        DrawFacts(body);
}

/***** the window *****/

static void Hide()
{
    InterlockedIncrement(&s_Turn);
    ShowWindow(s_hwnd, SW_HIDE);
    s_Canvas.Free();
    delete s_File;
    s_File = NULL;
    s_hwndOwner = NULL;
    s_HiddenAt = GetTickCount();
    SetTimer(s_hwnd, TIMER_WATCH, IDLE_MS, NULL);
}

/* A shortcut to a file shows that file. Never searches for a target that has moved. */
static BOOL FollowShortcut(LPCWSTR path, LPWSTR target)
{
    if (lstrcmpiW(PathFindExtensionW(path), L".lnk") != 0)
        return FALSE;
    IShellLinkW *link;
    IPersistFile *file;
    target[0] = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void **)&link)))
        return FALSE;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void **)&file)))
    {
        if (SUCCEEDED(file->Load(path, STGM_READ)))
            link->GetPath(target, MAX_PATH, NULL, 0);
        file->Release();
    }
    link->Release();
    /* a server that is away would make the window wait */
    return target[0] && !PathIsUNCW(target) && PathFileExistsW(target);
}

static void Show(HWND hwndOwner, LPCWSTR path)
{
    CCanvas &c = s_Canvas;
    WCHAR target[MAX_PATH];
    if (FollowShortcut(path, target))
        path = target;
    lstrcpynW(s_Path, path, _countof(s_Path));
    if (!IsWindowVisible(s_hwnd))
    {
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(hwndOwner, MONITOR_DEFAULTTONEAREST), &mi);
        INT w = mi.rcWork.right - mi.rcWork.left, h = mi.rcWork.bottom - mi.rcWork.top;
        c.ReadColors();
        INT cx = min(w * 62 / 100, c.S(1100)), cy = min(h * 76 / 100, c.S(840));
        INT x = mi.rcWork.left + (w - cx) / 2, y = mi.rcWork.top + (h - cy) / 2;
        if (!c.Glass(x, y, cx, cy, c.S(MARGIN)))
            return;
        if (s_Mono)
            DeleteObject(s_Mono);
        s_Mono = CreateFontW(-c.S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, FIXED_PITCH | FF_MODERN, L"Lucida Console");
        s_CloseHot = FALSE;
        SetWindowPos(s_hwnd, HWND_TOPMOST, x, y, cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetTimer(s_hwnd, TIMER_WATCH, 200, NULL);
    }
    s_hwndOwner = hwndOwner;

    SHFILEINFOW sfi = { 0 };
    HIMAGELIST himl = (HIMAGELIST)SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
    HICON hIcon = himl ? ImageList_GetIcon(himl, sfi.iIcon, ILD_NORMAL) : NULL;
    if (hIcon)
    {
        s_Icon.FromIcon(hIcon, c.S(32));
        s_BigIcon.FromIcon(hIcon, c.S(64));
        DestroyIcon(hIcon);
    }

    CLoaded *file = new CLoaded;
    RECT body = BodyRect();
    file->Turn = InterlockedIncrement(&s_Turn);
    file->cx = body.right - body.left;
    file->cy = body.bottom - body.top;
    lstrcpynW(file->Path, path, _countof(file->Path));
    DWORD id;
    HANDLE hThread = CreateThread(NULL, 0, LoadThread, file, 0, &id);
    if (hThread)
        CloseHandle(hThread);
    else
        delete file;
    /* the old file stays until the new one is there, so nothing blinks */
}

static LRESULT CALLBACK PeekProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_COPYDATA:
        {
            const COPYDATASTRUCT *data = (const COPYDATASTRUCT *)lParam;
            WCHAR path[MAX_PATH * 2];
            if (data->dwData != PAWPEEK_SHOW || data->cbData < sizeof(WCHAR) || data->cbData > sizeof(path))
                return FALSE;
            CopyMemory(path, data->lpData, data->cbData);
            path[data->cbData / sizeof(WCHAR) - 1] = 0;
            Show((HWND)wParam, path);
            return TRUE;
        }

        case PAWPEEK_HIDE:
            Hide();
            return 0;

        case PAWPEEK_OWNER:
            return (LRESULT)s_hwndOwner;

        case PAWPEEK_SCROLL:
        {
            RECT body = BodyRect();
            s_Scroll += (INT)(INT_PTR)wParam * (body.bottom - body.top - s_Canvas.S(40));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LOADED:
        {
            CLoaded *file = (CLoaded *)lParam;
            if (file->Turn != s_Turn)
            {
                delete file;
                return 0;
            }
            delete s_File;
            s_File = file;
            s_Scroll = 0;
            s_ScrollMax = -1;
            for (INT i = 0; i < MAX_NAMES; i++)
                s_Small[i].cx = 0;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_Canvas.hdc)
            {
                Draw();
                s_Canvas.Show(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_TIMER:
            if (!s_hwndOwner)
            {
                if (GetTickCount() - s_HiddenAt >= IDLE_MS - 1000)
                    DestroyWindow(hwnd);
            }
            else
            {
                /* it goes away with the folder it belongs to */
                HWND top = GetForegroundWindow();
                if (!IsWindow(s_hwndOwner) || (top && top != hwnd && top != GetAncestor(s_hwndOwner, GA_ROOT)))
                    Hide();
            }
            return 0;

        case WM_MOUSEMOVE:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            RECT rc = CloseRect();
            BOOL hot = PtInRect(&rc, pt);
            if (hot != s_CloseHot)
            {
                s_CloseHot = hot;
                InvalidateRect(hwnd, &rc, FALSE);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            s_CloseHot = FALSE;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_MOUSEWHEEL:
            s_Scroll -= GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA * s_Canvas.S(48);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONUP:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            RECT rc = CloseRect();
            if (PtInRect(&rc, pt))
                Hide();
            return 0;
        }

        case WM_LBUTTONDBLCLK:
        {
            WCHAR path[MAX_PATH * 2];
            lstrcpynW(path, s_Path, _countof(path));
            Hide();
            ShellExecuteW(NULL, NULL, path, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR cmdLine, int)
{
    g_hInstance = hInstance;
    LPWSTR end;
    HWND hwndOwner = (HWND)(ULONG_PTR)wcstoul(cmdLine, &end, 16);
    while (*end == L' ')
        end++;
    if (!IsWindow(hwndOwner) || !*end || FindWindowW(PAWPEEK_CLASS, NULL))
        return 1;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    InitCommonControls();
    ULONG_PTR token;
    GdiplusStartupInput input;
    GdiplusStartup(&token, &input, NULL);

    WNDCLASSEXW wc = { sizeof(wc), CS_DBLCLKS };
    wc.lpfnWndProc = PeekProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = PAWPEEK_CLASS;
    RegisterClassExW(&wc);
    s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, PAWPEEK_CLASS, NULL, WS_POPUP,
                             0, 0, 10, 10, NULL, NULL, hInstance, NULL);
    if (!s_hwnd)
        return 1;
    Show(hwndOwner, end);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ExitProcess(0);
}
