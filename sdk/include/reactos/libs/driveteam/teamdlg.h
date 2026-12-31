/*
 * PROJECT:     PawOS drive teams
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The "Team up drives" window that Setup and Drives share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#ifndef _TEAMDLG_H
#define _TEAMDLG_H

#define IDD_DRIVETEAM           29000
#define IDC_TEAM_DRIVES         29001
#define IDC_TEAM_SAFE           29002
#define IDC_TEAM_FAST           29003
#define IDC_TEAM_BIG            29004
#define IDC_TEAM_ROOM           29005
#define IDC_TEAM_NAME           29006
#define IDC_TEAM_HINT           29007

#ifndef RC_INVOKED

#include <driveteam/driveteam.h>

/* Last touch on the new drives, before anyone hears of the team. Runs in a thread of its own. */
typedef NTSTATUS (NTAPI *PDRIVETEAM_FINISH)(const ULONG* Disks, ULONG Count);

typedef struct _DRIVETEAM_DIALOG
{
    /* Set by the caller */
    BOOLEAN Gpt;                            /* See DriveTeamCreate() */
    ULONGLONG BootSize;
    PCWSTR Label;                           /* Suggested name */
    PDRIVETEAM_FINISH Finish;               /* Optional */

    /* Set if the dialog ends with IDOK */
    ULONG Count;
    ULONG Disks[BTRFS_TEAM_MAX];
    WCHAR Name[DRIVETEAM_NAME_LENGTH];      /* Device name of the team */
} DRIVETEAM_DIALOG, *PDRIVETEAM_DIALOG;

/* The resources of Instance need to include teamdlg.rc */
INT_PTR
DriveTeamDialog(
    _In_opt_ HWND hParent,
    _In_ HINSTANCE hInstance,
    _Inout_ PDRIVETEAM_DIALOG Team);

#endif
#endif /* _TEAMDLG_H */
