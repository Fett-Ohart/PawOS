/*
 * PROJECT:     PawOS driverless printing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Making the settings (DEVMODE) of a printer from what it can do
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#ifndef _PAWDEVMODE_H_
#define _PAWDEVMODE_H_

#define DEVMODE_SIZE (sizeof(DEVMODEW) + sizeof(PAWPRINT_DEVMODE))
#define EXTRA_OF(pdm) ((PPAWPRINT_DEVMODE)((PBYTE)(pdm) + (pdm)->dmSize))

/* Makes everything in the DEVMODE follow from the chosen paper */
static void
SetMedia(PDEVMODEW pdm, const PAWPRINT_CAPS *pCaps, DWORD iMedia)
{
    const PAWPRINT_MEDIA *pMedia = &pCaps->aMedia[iMedia];
    PPAWPRINT_DEVMODE pExtra = EXTRA_OF(pdm);

    pdm->dmPaperSize = (short)pMedia->lPaper;
    pdm->dmPaperWidth = (short)((pMedia->ulWidth + 5) / 10);
    pdm->dmPaperLength = (short)((pMedia->ulHeight + 5) / 10);
    StringCchCopyW(pdm->dmFormName, CCHFORMNAME, pMedia->szName);

    pExtra->ulPaperWidth = pMedia->ulWidth;
    pExtra->ulPaperHeight = pMedia->ulHeight;
    pExtra->ulMarginLeft = pMedia->ulMarginLeft;
    pExtra->ulMarginTop = pMedia->ulMarginTop;
    pExtra->ulMarginRight = pMedia->ulMarginRight;
    pExtra->ulMarginBottom = pMedia->ulMarginBottom;
}

/* Factory settings */
static void
InitDevmode(PDEVMODEW pdm, const PAWPRINT_CAPS *pCaps, LPCWSTR pwszName)
{
    PPAWPRINT_DEVMODE pExtra;

    ZeroMemory(pdm, DEVMODE_SIZE);
    StringCchCopyW(pdm->dmDeviceName, CCHDEVICENAME, pwszName ? pwszName : L"");
    pdm->dmSpecVersion = DM_SPECVERSION;
    pdm->dmDriverVersion = 0x100;
    pdm->dmSize = sizeof(DEVMODEW);
    pdm->dmDriverExtra = sizeof(PAWPRINT_DEVMODE);
    pdm->dmFields = DM_ORIENTATION | DM_PAPERSIZE | DM_PAPERLENGTH | DM_PAPERWIDTH |
                    DM_COPIES | DM_DEFAULTSOURCE | DM_PRINTQUALITY | DM_COLOR |
                    DM_DUPLEX | DM_YRESOLUTION | DM_COLLATE | DM_FORMNAME;
    pdm->dmOrientation = DMORIENT_PORTRAIT;
    pdm->dmCopies = 1;
    pdm->dmDefaultSource = DMBIN_AUTO;
    pdm->dmPrintQuality = (short)pCaps->ulDpi;
    pdm->dmYResolution = (short)pCaps->ulDpi;
    pdm->dmColor = (pCaps->ulFlags & PAWPRINT_CAP_COLOR) ? DMCOLOR_COLOR : DMCOLOR_MONOCHROME;
    pdm->dmDuplex = DMDUP_SIMPLEX;
    pdm->dmCollate = DMCOLLATE_TRUE;

    pExtra = EXTRA_OF(pdm);
    pExtra->ulMagic = PAWPRINT_DEVMODE_MAGIC;
    pExtra->cjSize = sizeof(*pExtra);
    pExtra->ulDpi = pCaps->ulDpi;
    pExtra->fColor = (pdm->dmColor == DMCOLOR_COLOR);

    SetMedia(pdm, pCaps, pCaps->iDefaultMedia);
}

#endif /* _PAWDEVMODE_H_ */
