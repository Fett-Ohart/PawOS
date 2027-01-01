/*
 * PROJECT:     PawOS scheduled tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asking the task service (library pawtaskc)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The same calls as in pawtask.idl, without the connection. A service that isn't running gives
 * SCHED_E_SERVICE_NOT_RUNNING. Free everything that comes back with TaskCall_Free....
 */

#pragma once

#include <pawtask_c.h>

#ifdef __cplusplus
extern "C" {
#endif

HRESULT TaskCall_Register(PCWSTR Path, PCWSTR Xml, DWORD Flags, DWORD LogonType, PCWSTR User, PCWSTR Password,
                          PWSTR *ActualPath, DWORD *Line, DWORD *Column);
HRESULT TaskCall_GetXml(PCWSTR Path, PWSTR *Xml);
HRESULT TaskCall_GetInfo(PCWSTR Path, TS_INFO *Info);
HRESULT TaskCall_Enum(PCWSTR Folder, BOOL Folders, BOOL Hidden, DWORD *Count, TS_NAME **Names);
HRESULT TaskCall_CreateFolder(PCWSTR Path);
HRESULT TaskCall_Delete(PCWSTR Path, BOOL Folder);
HRESULT TaskCall_Enable(PCWSTR Path, BOOL Enable);
HRESULT TaskCall_Run(PCWSTR Path, PCWSTR Argument, DWORD Flags, GUID *Id);
HRESULT TaskCall_EnumRuns(PCWSTR Path, BOOL Hidden, DWORD *Count, TS_RUN **Runs);
HRESULT TaskCall_Stop(PCWSTR Path, const GUID *Id);

void TaskCall_Free(void *Memory);                       /* a text, or Info.Owner */
void TaskCall_FreeNames(DWORD Count, TS_NAME *Names);
void TaskCall_FreeRuns(DWORD Count, TS_RUN *Runs);

#ifdef __cplusplus
}
#endif
