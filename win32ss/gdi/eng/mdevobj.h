#ifndef __WIN32K_MDEVOBJ_H
#define __WIN32K_MDEVOBJ_H

/* Type definitions ***********************************************************/

typedef struct _PDEVOBJ *PPDEVOBJ;

#define MAX_DISPLAYS 16

typedef struct _MDEVDISPLAY
{
    PPDEVOBJ ppdev;
    struct _GRAPHICS_DEVICE *pGraphicsDevice;
    PDEVMODEW pdm;      /* Mode to be set. Only used while the layout changes */
    BOOL bPosition;     /* Is the position in rcl a wish (TRUE), or is any place fine? */
    RECTL rcl;          /* Place on the virtual screen */
    ULONG iMaster;      /* The display that this one repeats ("duplicate"), or its own index */
} MDEVDISPLAY, *PMDEVDISPLAY;

typedef struct _MDEVOBJ
{
    ULONG cDev;
    ULONG iPrimary;
    RECTL rclVirtual;   /* The rectangle around all displays */
    PPDEVOBJ ppdevGlobal;
    MDEVDISPLAY dev[MAX_DISPLAYS];
} MDEVOBJ, *PMDEVOBJ;

/* Globals ********************************************************************/

extern PMDEVOBJ gpmdev; /* FIXME: should be stored in gpDispInfo->pmdev */

/* Function prototypes ********************************************************/

VOID
MDEVOBJ_vEnable(
    _Inout_ PMDEVOBJ pmdev);

BOOL
MDEVOBJ_bDisable(
    _Inout_ PMDEVOBJ pmdev);

PMDEVOBJ
MDEVOBJ_Create(VOID);

VOID
MDEVOBJ_vDestroy(
    _Inout_ PMDEVOBJ pmdev);

/* Allocates an empty MDEV, to be filled in for PDEVOBJ_bChangeLayout */
PMDEVOBJ
MDEVOBJ_Alloc(VOID);

/* Moves the displays so that they touch each other without overlapping and the
 * primary one is at (0,0). Fills in iPrimary, rclVirtual and iMaster. */
VOID
MDEVOBJ_vArrange(
    _Inout_ PMDEVOBJ pmdev);

/* Makes pmdevNew the current MDEV (the caller fills in pGraphicsDevice, pdm
 * and rcl of every display and calls MDEVOBJ_vArrange). On success pmdevNew
 * belongs to win32k, on failure it stays with the caller. */
BOOL
PDEVOBJ_bChangeLayout(
    _Inout_ PMDEVOBJ pmdevNew);

#endif /* !__WIN32K_MDEVOBJ_H */
