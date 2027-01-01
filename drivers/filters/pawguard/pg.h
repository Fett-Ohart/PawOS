/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of pawguard.sys share
 */

#pragma once

#include <ntifs.h>
#include <drivers/pawguard/pawgate.h>
#include <drivers/pawguard/pawseal.h>
#include <drivers/pawguard/pawwatch.h>
#include <drivers/pawguard/pawguard.h>

#define PG_TAG              'drGP'

/* pawguard.c */
BOOLEAN PgIsChecker(VOID);              /* does the current process answer the door? */
VOID PgGetProcessPath(_In_ PEPROCESS Process, _Out_writes_(PAWGUARD_MAX_PATH) PWCHAR Path);

/* watch.c */
VOID PwInit(VOID);
ULONG PwCount(VOID);                    /* all documents that became noise since the start */
NTSTATUS PwNextHeld(_In_ PFILE_OBJECT Handle, _Out_ PPAWGUARD_HELD Held, _Out_ PULONG_PTR Information);
NTSTATUS PwAnswerHeld(_In_ PPAWGUARD_ANSWER Answer);
VOID PwSignOff(_In_ PFILE_OBJECT Handle);
