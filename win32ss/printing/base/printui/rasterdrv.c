/*
 * PROJECT:     PawOS driverless printing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The settings half of the printer driver: paper, color, copies
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * winspool loads this DLL as the "configuration file" of every printer and
 * asks it what the printer can do. The answers were stored by ippmon.dll when
 * it met the printer.
 */

#define UNICODE
#define _UNICODE

#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winreg.h"
#include "winspool.h"
#include "winddiui.h"
#include "strsafe.h"
#include "pawprint.h"
#include "../../include/pawdevmode.h"

#include "wine/debug.h"
#include "rasterdrv.h"
#include "queue.h"

WINE_DEFAULT_DEBUG_CHANNEL(printui);

/* Not in our headers for older targets */
#ifndef DC_COLLATE
#define DC_COLLATE      22
#endif
#ifndef DC_STAPLE
#define DC_STAPLE       30
#endif
#ifndef DC_COLORDEVICE
#define DC_COLORDEVICE  32
#endif

#define ghInstPrintUI GetModuleHandleW(L"printui.dll")

/* For a printer that never told us anything */
static const struct
{
    PAWPRINT_CAPS Caps;
    PAWPRINT_MEDIA More[1];
} FallbackCaps =
{
    {
        PAWPRINT_CAPS_VERSION, PAWPRINT_CAP_COLOR, 300, 1, 0, 2,
        { { 21590, 27940, 423, 423, 423, 423, DMPAPER_LETTER, L"Letter" } }
    },
    { { 21000, 29700, 423, 423, 423, 423, DMPAPER_A4, L"A4" } }
};

static PPAWPRINT_CAPS
GetCaps(HANDLE hPrinter)
{
    PPAWPRINT_CAPS pCaps;
    DWORD cb = 0, dwType;

    if (GetPrinterDataW(hPrinter, (LPWSTR)PAWPRINT_CAPS_VALUE, &dwType, NULL, 0, &cb) == ERROR_MORE_DATA &&
        cb >= sizeof(PAWPRINT_CAPS))
    {
        pCaps = HeapAlloc(GetProcessHeap(), 0, cb);
        if (!pCaps)
            return NULL;

        if (GetPrinterDataW(hPrinter, (LPWSTR)PAWPRINT_CAPS_VALUE, &dwType, (LPBYTE)pCaps, cb, &cb) == ERROR_SUCCESS &&
            pCaps->ulVersion == PAWPRINT_CAPS_VERSION &&
            pCaps->cMedia && pCaps->cMedia <= 1000 &&
            pCaps->iDefaultMedia < pCaps->cMedia &&
            FIELD_OFFSET(PAWPRINT_CAPS, aMedia) + pCaps->cMedia * sizeof(PAWPRINT_MEDIA) <= cb)
        {
            return pCaps;
        }

        WARN("The stored abilities of the printer are damaged\n");
        HeapFree(GetProcessHeap(), 0, pCaps);
    }

    pCaps = HeapAlloc(GetProcessHeap(), 0, sizeof(FallbackCaps));
    if (pCaps)
        CopyMemory(pCaps, &FallbackCaps, sizeof(FallbackCaps));
    return pCaps;
}

/* Takes over what the program asked for, as far as the printer can do it */
static void
MergeDevmode(PDEVMODEW pdm, const PAWPRINT_CAPS *pCaps, const DEVMODEW *pdmIn)
{
    DWORD dwFields, i;

#define HAS(Field, Member) ((dwFields & (Field)) && \
    pdmIn->dmSize >= FIELD_OFFSET(DEVMODEW, Member) + sizeof(pdmIn->Member))

    if (!pdmIn || pdmIn->dmSize < FIELD_OFFSET(DEVMODEW, dmFields) + sizeof(DWORD))
        return;
    dwFields = pdmIn->dmFields;

    if (HAS(DM_ORIENTATION, dmOrientation) &&
        (pdmIn->dmOrientation == DMORIENT_PORTRAIT || pdmIn->dmOrientation == DMORIENT_LANDSCAPE))
    {
        pdm->dmOrientation = pdmIn->dmOrientation;
    }

    /* First by number, then by size (2 mm off is close enough), then by name */
    i = pCaps->cMedia;
    if (HAS(DM_PAPERSIZE, dmPaperSize) && pdmIn->dmPaperSize != 0 &&
        pdmIn->dmPaperSize != DMPAPER_USER)
    {
        for (i = 0; i < pCaps->cMedia; i++)
            if ((short)pCaps->aMedia[i].lPaper == pdmIn->dmPaperSize)
                break;
    }
    if (i == pCaps->cMedia && HAS(DM_PAPERWIDTH, dmPaperWidth) && HAS(DM_PAPERLENGTH, dmPaperLength))
    {
        for (i = 0; i < pCaps->cMedia; i++)
            if (abs((int)(pCaps->aMedia[i].ulWidth / 10) - pdmIn->dmPaperWidth) <= 20 &&
                abs((int)(pCaps->aMedia[i].ulHeight / 10) - pdmIn->dmPaperLength) <= 20)
                break;
    }
    if (i == pCaps->cMedia && HAS(DM_FORMNAME, dmFormName))
    {
        for (i = 0; i < pCaps->cMedia; i++)
            if (!_wcsnicmp(pCaps->aMedia[i].szName, pdmIn->dmFormName, CCHFORMNAME))
                break;
    }
    if (i < pCaps->cMedia)
        SetMedia(pdm, pCaps, i);

    if (HAS(DM_COPIES, dmCopies) && pdmIn->dmCopies >= 1)
        pdm->dmCopies = (short)min((DWORD)pdmIn->dmCopies, max(pCaps->ulMaxCopies, 1));

    if (HAS(DM_COLOR, dmColor) && (pCaps->ulFlags & PAWPRINT_CAP_COLOR) &&
        (pdmIn->dmColor == DMCOLOR_COLOR || pdmIn->dmColor == DMCOLOR_MONOCHROME))
    {
        pdm->dmColor = pdmIn->dmColor;
        EXTRA_OF(pdm)->fColor = (pdm->dmColor == DMCOLOR_COLOR);
    }

    if (HAS(DM_DUPLEX, dmDuplex) && (pCaps->ulFlags & PAWPRINT_CAP_DUPLEX) &&
        pdmIn->dmDuplex >= DMDUP_SIMPLEX && pdmIn->dmDuplex <= DMDUP_HORIZONTAL)
    {
        pdm->dmDuplex = pdmIn->dmDuplex;
    }

    if (HAS(DM_COLLATE, dmCollate))
        pdm->dmCollate = pdmIn->dmCollate ? DMCOLLATE_TRUE : DMCOLLATE_FALSE;

#undef HAS
}

static PDEVMODEW
BuildDevmode(HANDLE hPrinter, LPCWSTR pwszName, const PAWPRINT_CAPS *pCaps, const DEVMODEW *pdmIn)
{
    PDEVMODEW pdm;
    PPRINTER_INFO_2W pi2;
    DWORD cb = 0;

    pdm = HeapAlloc(GetProcessHeap(), 0, DEVMODE_SIZE);
    if (!pdm)
        return NULL;

    InitDevmode(pdm, pCaps, pwszName);

    /* On top of that, what was chosen as default for this printer */
    if (!GetPrinterW(hPrinter, 2, NULL, 0, &cb) && GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        pi2 = HeapAlloc(GetProcessHeap(), 0, cb);
        if (pi2)
        {
            if (GetPrinterW(hPrinter, 2, (LPBYTE)pi2, cb, &cb))
            {
                /* Anything not from us is about another printer driver */
                if (pi2->pDevMode && pi2->pDevMode->dmDriverExtra == sizeof(PAWPRINT_DEVMODE) &&
                    EXTRA_OF(pi2->pDevMode)->ulMagic == PAWPRINT_DEVMODE_MAGIC)
                {
                    MergeDevmode(pdm, pCaps, pi2->pDevMode);
                }
                if (pi2->pPrinterName)
                    StringCchCopyW(pdm->dmDeviceName, CCHDEVICENAME, pi2->pPrinterName);
            }
            HeapFree(GetProcessHeap(), 0, pi2);
        }
    }

    MergeDevmode(pdm, pCaps, pdmIn);
    return pdm;
}

/* The settings window ********************************************************/

typedef struct _DIALOG_DATA
{
    PDEVMODEW pdm;
    PPAWPRINT_CAPS pCaps;
} DIALOG_DATA, *PDIALOG_DATA;

static INT_PTR CALLBACK
SettingsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PDIALOG_DATA pData = (PDIALOG_DATA)GetWindowLongPtrW(hDlg, GWLP_USERDATA);
    LRESULT iItem;
    DWORD i;

    switch (uMsg)
    {
        case WM_INITDIALOG:
            pData = (PDIALOG_DATA)lParam;
            SetWindowLongPtrW(hDlg, GWLP_USERDATA, lParam);

            for (i = 0; i < pData->pCaps->cMedia; i++)
            {
                iItem = SendDlgItemMessageW(hDlg, IDC_PAPER, CB_ADDSTRING, 0,
                                            (LPARAM)pData->pCaps->aMedia[i].szName);
                SendDlgItemMessageW(hDlg, IDC_PAPER, CB_SETITEMDATA, iItem, i);
                if ((short)pData->pCaps->aMedia[i].lPaper == pData->pdm->dmPaperSize)
                    SendDlgItemMessageW(hDlg, IDC_PAPER, CB_SETCURSEL, iItem, 0);
            }

            CheckRadioButton(hDlg, IDC_PORTRAIT, IDC_LANDSCAPE,
                             pData->pdm->dmOrientation == DMORIENT_LANDSCAPE ? IDC_LANDSCAPE : IDC_PORTRAIT);
            CheckRadioButton(hDlg, IDC_COLOR, IDC_GRAY,
                             pData->pdm->dmColor == DMCOLOR_COLOR ? IDC_COLOR : IDC_GRAY);
            CheckRadioButton(hDlg, IDC_ONESIDED, IDC_SHORTEDGE,
                             pData->pdm->dmDuplex == DMDUP_VERTICAL ? IDC_LONGEDGE :
                             pData->pdm->dmDuplex == DMDUP_HORIZONTAL ? IDC_SHORTEDGE : IDC_ONESIDED);
            EnableWindow(GetDlgItem(hDlg, IDC_COLOR), !!(pData->pCaps->ulFlags & PAWPRINT_CAP_COLOR));
            EnableWindow(GetDlgItem(hDlg, IDC_LONGEDGE), !!(pData->pCaps->ulFlags & PAWPRINT_CAP_DUPLEX));
            EnableWindow(GetDlgItem(hDlg, IDC_SHORTEDGE), !!(pData->pCaps->ulFlags & PAWPRINT_CAP_DUPLEX));
            SetDlgItemInt(hDlg, IDC_COPIES, pData->pdm->dmCopies, FALSE);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDOK:
                    iItem = SendDlgItemMessageW(hDlg, IDC_PAPER, CB_GETCURSEL, 0, 0);
                    if (iItem != CB_ERR)
                    {
                        SetMedia(pData->pdm, pData->pCaps,
                                 (DWORD)SendDlgItemMessageW(hDlg, IDC_PAPER, CB_GETITEMDATA, iItem, 0));
                    }
                    pData->pdm->dmOrientation = IsDlgButtonChecked(hDlg, IDC_LANDSCAPE) ?
                                                DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
                    pData->pdm->dmColor = IsDlgButtonChecked(hDlg, IDC_COLOR) ?
                                          DMCOLOR_COLOR : DMCOLOR_MONOCHROME;
                    EXTRA_OF(pData->pdm)->fColor = (pData->pdm->dmColor == DMCOLOR_COLOR);
                    pData->pdm->dmDuplex = IsDlgButtonChecked(hDlg, IDC_LONGEDGE) ? DMDUP_VERTICAL :
                                           IsDlgButtonChecked(hDlg, IDC_SHORTEDGE) ? DMDUP_HORIZONTAL :
                                           DMDUP_SIMPLEX;
                    i = GetDlgItemInt(hDlg, IDC_COPIES, NULL, FALSE);
                    pData->pdm->dmCopies = (short)max(1, min(i, max(pData->pCaps->ulMaxCopies, 1)));
                    EndDialog(hDlg, IDOK);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }

    return FALSE;
}

/* Driver functions ***********************************************************/

/* What DocumentProperties does without a window: returns the size of the
 * DEVMODE, or fills one in */
static LONG
FillDevmode(PDOCUMENTPROPERTYHEADER pHeader, HWND hWndOwner, BOOL bPrompt)
{
    PPAWPRINT_CAPS pCaps;
    PDEVMODEW pdm;
    DIALOG_DATA Data;
    LONG Result = 1;

    if (!bPrompt && (!pHeader->fMode || !pHeader->pdmOut))
        return DEVMODE_SIZE;

    pCaps = GetCaps(pHeader->hPrinter);
    if (!pCaps)
        return -1;

    pdm = BuildDevmode(pHeader->hPrinter, pHeader->pszPrinterName, pCaps,
                       (pHeader->fMode & DM_IN_BUFFER) ? pHeader->pdmIn : NULL);
    if (!pdm)
    {
        HeapFree(GetProcessHeap(), 0, pCaps);
        return -1;
    }

    if (bPrompt)
    {
        ULONG_PTR Cookie;
        BOOL bBegun = BeginModernLook(&Cookie);

        Data.pdm = pdm;
        Data.pCaps = pCaps;
        Result = (LONG)DialogBoxParamW(ghInstPrintUI, MAKEINTRESOURCEW(IDD_SETTINGS),
                                       hWndOwner, SettingsDlgProc, (LPARAM)&Data);
        EndModernLook(bBegun, Cookie);
    }

    if (pHeader->pdmOut && (pHeader->fMode & DM_OUT_BUFFER) && Result != IDCANCEL && Result != -1)
    {
        /* Older programs reserve room for the public part only */
        if (pHeader->cbOut >= (LONG)DEVMODE_SIZE)
            CopyMemory(pHeader->pdmOut, pdm, DEVMODE_SIZE);
        else
            Result = -1;
    }

    HeapFree(GetProcessHeap(), 0, pdm);
    HeapFree(GetProcessHeap(), 0, pCaps);
    return Result;
}

LONG WINAPI
DrvDocumentPropertySheets(PPROPSHEETUI_INFO pPSUIInfo, LPARAM lParam)
{
    if (pPSUIInfo)
        return -1; /* Our window is not a property sheet, see DrvPawSettingsDialog */

    return FillDevmode((PDOCUMENTPROPERTYHEADER)lParam, NULL, FALSE);
}

/* Not known elsewhere: winspool calls it for the "Properties" button of the
 * print window. Returns IDOK, IDCANCEL or -1 */
LONG WINAPI
DrvPawSettingsDialog(HWND hWndOwner, PDOCUMENTPROPERTYHEADER pHeader)
{
    return FillDevmode(pHeader, hWndOwner, TRUE);
}

DWORD WINAPI
DrvDeviceCapabilities(HANDLE hPrinter, LPWSTR pDeviceName, WORD wCapability, PVOID pOutput, PDEVMODEW pdmIn)
{
    PPAWPRINT_CAPS pCaps;
    DWORD i, dwResult = GDI_ERROR;
    DWORD cxMin = MAXDWORD, cyMin = MAXDWORD, cxMax = 0, cyMax = 0;
    PDEVMODEW pdm;

    pCaps = GetCaps(hPrinter);
    if (!pCaps)
        return GDI_ERROR;

    switch (wCapability)
    {
        case DC_PAPERS:
            for (i = 0; pOutput && i < pCaps->cMedia; i++)
                ((PWORD)pOutput)[i] = (WORD)pCaps->aMedia[i].lPaper;
            dwResult = pCaps->cMedia;
            break;

        case DC_PAPERSIZE:
            for (i = 0; pOutput && i < pCaps->cMedia; i++)
            {
                ((LPPOINT)pOutput)[i].x = (pCaps->aMedia[i].ulWidth + 5) / 10;
                ((LPPOINT)pOutput)[i].y = (pCaps->aMedia[i].ulHeight + 5) / 10;
            }
            dwResult = pCaps->cMedia;
            break;

        case DC_PAPERNAMES:
            for (i = 0; pOutput && i < pCaps->cMedia; i++)
            {
                ZeroMemory((PWCHAR)pOutput + i * 64, 64 * sizeof(WCHAR));
                StringCchCopyW((PWCHAR)pOutput + i * 64, 64, pCaps->aMedia[i].szName);
            }
            dwResult = pCaps->cMedia;
            break;

        case DC_MINEXTENT:
        case DC_MAXEXTENT:
            for (i = 0; i < pCaps->cMedia; i++)
            {
                cxMin = min(cxMin, pCaps->aMedia[i].ulWidth / 10);
                cyMin = min(cyMin, pCaps->aMedia[i].ulHeight / 10);
                cxMax = max(cxMax, pCaps->aMedia[i].ulWidth / 10);
                cyMax = max(cyMax, pCaps->aMedia[i].ulHeight / 10);
            }
            dwResult = (wCapability == DC_MINEXTENT) ? MAKELONG(cxMin, cyMin) : MAKELONG(cxMax, cyMax);
            break;

        case DC_BINS:
            if (pOutput)
                *(PWORD)pOutput = DMBIN_AUTO;
            dwResult = 1;
            break;

        case DC_BINNAMES:
            if (pOutput)
            {
                ZeroMemory(pOutput, 24 * sizeof(WCHAR));
                LoadStringW(ghInstPrintUI, IDS_BIN_AUTO, pOutput, 24);
            }
            dwResult = 1;
            break;

        case DC_ENUMRESOLUTIONS:
            if (pOutput)
            {
                ((PLONG)pOutput)[0] = pCaps->ulDpi;
                ((PLONG)pOutput)[1] = pCaps->ulDpi;
            }
            dwResult = 1;
            break;

        case DC_FIELDS:
            pdm = HeapAlloc(GetProcessHeap(), 0, DEVMODE_SIZE);
            if (pdm)
            {
                InitDevmode(pdm, pCaps, pDeviceName);
                dwResult = pdm->dmFields;
                HeapFree(GetProcessHeap(), 0, pdm);
            }
            break;

        case DC_DUPLEX:      dwResult = !!(pCaps->ulFlags & PAWPRINT_CAP_DUPLEX); break;
        case DC_COLORDEVICE: dwResult = !!(pCaps->ulFlags & PAWPRINT_CAP_COLOR); break;
        case DC_COPIES:      dwResult = max(pCaps->ulMaxCopies, 1); break;
        case DC_COLLATE:     dwResult = (pCaps->ulMaxCopies > 1); break;
        case DC_SIZE:        dwResult = sizeof(DEVMODEW); break;
        case DC_EXTRA:       dwResult = sizeof(PAWPRINT_DEVMODE); break;
        case DC_VERSION:     dwResult = DM_SPECVERSION; break;
        case DC_DRIVER:      dwResult = 0x100; break;
        case DC_ORIENTATION: dwResult = 90; break;
        case DC_TRUETYPE:    dwResult = DCTT_BITMAP; break;
        case DC_STAPLE:      dwResult = 0; break;

        default:
            TRACE("Capability %u isn't known here\n", wCapability);
            break;
    }

    HeapFree(GetProcessHeap(), 0, pCaps);
    return dwResult;
}
