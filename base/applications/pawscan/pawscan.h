/*
 * PROJECT:     PawOS Scan
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Common declarations
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#pragma once

#include "precomp.h"
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

/* What one source (the glass or the feeder) can do. Sizes are in 1/300 inch */
typedef struct _SCAN_SOURCE
{
    BOOL bPresent;
    ULONG ulMaxWidth, ulMaxHeight;
    BOOL bColor, bGray;
    BOOL bJpeg;
    ULONG aulDpi[32];
    ULONG cDpi;
} SCAN_SOURCE, *PSCAN_SOURCE;

typedef struct _SCANNER
{
    WCHAR wszName[128];
    ENDPOINT Endpoint;          /* The path is the root of the scanner's documents, without a slash at the end */
    BOOL bAsked;
    SCAN_SOURCE Glass;
    SCAN_SOURCE Feeder;
    CHAR szVersion[16];
} SCANNER, *PSCANNER;

typedef struct _SCAN_WISH
{
    BOOL bColor;
    ULONG ulDpi;
    ULONG ulWidth, ulHeight;    /* 1/300 inch, 0 for all there is */
    BOOL bFeeder;
} SCAN_WISH, *PSCAN_WISH;

typedef struct _PAGE
{
    PBYTE pj;                   /* A JPEG file */
    ULONG cj;
    ULONG ulWidth, ulHeight, ulDpi;
    ULONG cComponents;
    HBITMAP hbmSmall;
    LONG cxSmall, cySmall;
} PAGE, *PPAGE;

/* Called with every page that comes in. The page's bytes then belong to the callee */
typedef VOID (*PGOT_PAGE)(PVOID pContext, PBYTE pj, ULONG cj);

/* escl.c */
DWORD AskScanner(PSCANNER pScanner);
DWORD Scan(PSCANNER pScanner, const SCAN_WISH *pWish, PGOT_PAGE pfnGotPage, PCANCELED pfnCanceled, PVOID pContext);

/* save.c */
BOOL ReadJpegSize(PPAGE pPage);
BOOL SaveJpeg(PCWSTR pwszFile, const PAGE *pPage);
BOOL SavePng(PCWSTR pwszFile, const PAGE *pPage);
BOOL SavePdf(PCWSTR pwszFile, const PAGE *pPages, ULONG cPages);
BOOL MakeSmall(PPAGE pPage, LONG cxMax, LONG cyMax);
BOOL PrintPages(HWND hWnd, const PAGE *pPages, ULONG cPages);
