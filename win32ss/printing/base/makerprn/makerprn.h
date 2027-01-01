/*
 * PROJECT:     PawOS print system
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runs the printer driver of a printer's maker
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#ifndef _MAKERPRN_H_
#define _MAKERPRN_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winddi.h>
#include <winspool.h>
#include <winddiui.h>
#include <winreg.h>
#include <psapi.h>
#include <io.h>
#include <fcntl.h>
#include <pawprint.h>

#ifndef DC_COLORDEVICE
#define DC_COLORDEVICE  32
#endif

typedef struct _HOSTFN
{
    PCSTR pszName;
    PROC pfn;
} HOSTFN;

/* A surface as the driver sees it, with what we remember about it behind it */
typedef struct _HOSTSURF
{
    SURFOBJ so;
    ULONG flHooks;
    BOOL bBanding;
    BOOL bOwnBits;
} HOSTSURF;

#define SurfOf(pso) CONTAINING_RECORD(pso, HOSTSURF, so)

typedef struct _HOSTCLIP
{
    CLIPOBJ co;
    BOOL bDone;
} HOSTCLIP;

extern BOOL bVerbose;
extern const HOSTFN aEngFns[];
extern XLATEOBJ xloTrivial;

VOID Say(const char *pszFormat, ...);
#define Trace(...) do { if (bVerbose) Say(__VA_ARGS__); } while (0)

PFN DriverFn(ULONG iFunc);
DHPDEV DriverDevice(VOID);

SURFOBJ * APIENTRY HostLockSurface(HSURF hsurf);
HBITMAP APIENTRY HostCreateBitmap(SIZEL sizl, LONG lWidth, ULONG iFormat, FLONG fl, PVOID pvBits);
BOOL APIENTRY HostDeleteSurface(HSURF hsurf);
BOOL APIENTRY HostStretchBlt(SURFOBJ *psoDst, SURFOBJ *psoSrc, SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo,
                             COLORADJUSTMENT *pca, POINTL *pptlHTOrg, RECTL *prclDst, RECTL *prclSrc, POINTL *pptlMask,
                             ULONG iMode);
BOOL APIENTRY HostCopyBits(SURFOBJ *psoDst, SURFOBJ *psoSrc, CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclDst,
                           POINTL *pptlSrc);
VOID HostInitClip(HOSTCLIP *pClip, const RECTL *prcl);
VOID HostDefaultColorAdjustment(COLORADJUSTMENT *pca);

#endif /* _MAKERPRN_H_ */
