/*
 * PROJECT:     ReactOS Picture and Fax Viewer
 * LICENSE:     GPL-2.0 (https://spdx.org/licenses/GPL-2.0)
 * PURPOSE:     Prints a picture as large as the paper allows
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "shimgvw.h"
#include <commdlg.h>
#include <shellapi.h>

EXTERN_C HRESULT LoadImageFromPath(LPCWSTR Path, GpImage** ppImage);

#define MAX_DPI     300     /* Nobody sees more in a photo, and it keeps the memory small */
#define MIN_DPI     75      /* Small pictures don't grow until only squares are left */

/* The picture on white, in the size it has on the paper */
static BOOL
DrawPicture(HDC hDC, GpImage *Image, const RECT *Target, INT Width, INT Height)
{
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER) } };
    GpGraphics *Graphics = NULL;
    BOOL Ret = FALSE;
    HBITMAP hBitmap;
    PVOID Bits;
    HDC hMemDC;

    Info.bmiHeader.biWidth = Width;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 24;
    Info.bmiHeader.biCompression = BI_RGB;

    hMemDC = CreateCompatibleDC(NULL);
    hBitmap = CreateDIBSection(NULL, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    if (hMemDC && hBitmap)
    {
        HGDIOBJ hOld = SelectObject(hMemDC, hBitmap);

        PatBlt(hMemDC, 0, 0, Width, Height, WHITENESS);
        if (GdipCreateFromHDC(hMemDC, &Graphics) == Ok)
        {
            GdipSetInterpolationMode(Graphics, InterpolationModeHighQualityBicubic);
            GdipSetPixelOffsetMode(Graphics, PixelOffsetModeHalf);
            Ret = GdipDrawImageRectI(Graphics, Image, 0, 0, Width, Height) == Ok;
            GdipDeleteGraphics(Graphics);
        }
        GdiFlush();
        SelectObject(hMemDC, hOld);

        if (Ret)
        {
            SetStretchBltMode(hDC, COLORONCOLOR);
            Ret = StretchDIBits(hDC, Target->left, Target->top, Target->right - Target->left, Target->bottom - Target->top,
                                0, 0, Width, Height, Bits, &Info, DIB_RGB_COLORS, SRCCOPY) > 0;
        }
    }
    if (hBitmap)
        DeleteObject(hBitmap);
    if (hMemDC)
        DeleteDC(hMemDC);
    return Ret;
}

static BOOL
PrintPicture(HDC hDC, GpImage *Image, PCWSTR Name)
{
    INT PageWidth = GetDeviceCaps(hDC, HORZRES), PageHeight = GetDeviceCaps(hDC, VERTRES);
    INT DpiX = GetDeviceCaps(hDC, LOGPIXELSX), DpiY = GetDeviceCaps(hDC, LOGPIXELSY);
    double InchWidth, InchHeight, Scale;
    DOCINFOW Doc = { sizeof(Doc), Name };
    UINT Width = 0, Height = 0, Swap;
    INT Dpi;
    RECT Target;

    GdipGetImageWidth(Image, &Width);
    GdipGetImageHeight(Image, &Height);
    if (!Width || !Height || PageWidth <= 0 || PageHeight <= 0 || DpiX <= 0 || DpiY <= 0)
        return FALSE;

    InchWidth = (double)PageWidth / DpiX;
    InchHeight = (double)PageHeight / DpiY;

    /* A wide picture on a high page lies down, that's nearly twice as large */
    if ((Width > Height) != (InchWidth > InchHeight) && Width != Height)
    {
        if (GdipImageRotateFlip(Image, Rotate90FlipNone) != Ok)
            return FALSE;
        Swap = Width;
        Width = Height;
        Height = Swap;
    }

    /* Inches per dot of the picture */
    Scale = min(InchWidth / Width, InchHeight / Height);
    Scale = min(Scale, 1.0 / MIN_DPI);
    InchWidth = Width * Scale;
    InchHeight = Height * Scale;

    Target.left = (PageWidth - (INT)(InchWidth * DpiX)) / 2;
    Target.top = (PageHeight - (INT)(InchHeight * DpiY)) / 2;
    Target.right = Target.left + max((INT)(InchWidth * DpiX), 1);
    Target.bottom = Target.top + max((INT)(InchHeight * DpiY), 1);

    if (StartDocW(hDC, &Doc) <= 0)
        return FALSE;
    Dpi = min(min(DpiX, DpiY), MAX_DPI);
    if (StartPage(hDC) > 0 &&
        DrawPicture(hDC, Image, &Target, max((INT)(InchWidth * Dpi), 1), max((INT)(InchHeight * Dpi), 1)) &&
        EndPage(hDC) > 0)
    {
        return EndDoc(hDC) > 0;
    }
    AbortDoc(hDC);
    return FALSE;
}

/* The command line is a file, or /pt, a file and a printer */
VOID
PrintFromCommandLine(HWND hwnd, PCWSTR Arguments)
{
    struct GdiplusStartupInput Input = { 1 };
    PRINTDLGW Dialog = { sizeof(Dialog) };
    BOOL Done = FALSE, Canceled = FALSE;
    GpImage *Image = NULL;
    PCWSTR File, Printer = NULL;
    ULONG_PTR Token;
    HRESULT hrCoInit;
    HDC hDC = NULL;
    LPWSTR *Words;
    INT Count = 0;

    Words = Arguments && *Arguments ? CommandLineToArgvW(Arguments, &Count) : NULL;
    if (!Words)
        return;
    File = Words[0];
    if (Count >= 3 && !lstrcmpiW(File, L"/pt"))
    {
        File = Words[1];
        Printer = Words[2];
    }

    hrCoInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (GdiplusStartup(&Token, &Input, NULL) == Ok)
    {
        /* This also turns phone photos upright */
        if (SUCCEEDED(LoadImageFromPath(File, &Image)) && Image)
        {
            if (Printer)
            {
                hDC = CreateDCW(L"WINSPOOL", Printer, NULL, NULL);
            }
            else
            {
                Dialog.hwndOwner = hwnd;
                Dialog.Flags = PD_RETURNDC | PD_NOSELECTION | PD_NOPAGENUMS | PD_USEDEVMODECOPIESANDCOLLATE;
                if (PrintDlgW(&Dialog))
                    hDC = Dialog.hDC;
                else
                    Canceled = TRUE;    /* Or it has already said what's wrong */
                if (Dialog.hDevMode)
                    GlobalFree(Dialog.hDevMode);
                if (Dialog.hDevNames)
                    GlobalFree(Dialog.hDevNames);
            }
            if (hDC)
            {
                Done = PrintPicture(hDC, Image, PathFindFileNameW(File));
                DeleteDC(hDC);
            }
            GdipDisposeImage(Image);
        }
        GdiplusShutdown(Token);
    }
    if (!Done && !Canceled)
        ErrorBox(hwnd, Image ? ERROR_PRINT_CANCELLED : ERROR_INVALID_DATA);
    if (SUCCEEDED(hrCoInit))
        CoUninitialize();
    LocalFree(Words);
}
