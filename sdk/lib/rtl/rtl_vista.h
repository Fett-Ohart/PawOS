/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS System Libraries
 * FILE:            lib/rtl/rtl.h
 * PURPOSE:         Run-Time Libary Header
 * PROGRAMMER:      Alex Ionescu
 */

#ifndef RTL_VISTA_H
#define RTL_VISTA_H

#undef _WIN32_WINNT
#undef WINVER
#define _WIN32_WINNT 0x600
#define WINVER 0x600

/* Main RTL Header */
#include "rtl.h"

/* While a process exits, one thread is left to call the DLLs' entry points;
   ExitProcess() ended all others, wherever they stood. A lock one of them held
   is never released, and nobody will ever send a wakeup, so waiting for either
   can only hang. Windows ends the process at such a point instead, without
   calling the remaining entry points. So do we. */
NTSYSAPI
BOOLEAN
NTAPI
RtlDllShutdownInProgress(VOID);

FORCEINLINE
VOID
RtlpEndProcessIfNobodyIsLeft(VOID)
{
    if (RtlDllShutdownInProgress())
        NtTerminateProcess(NtCurrentProcess(), STATUS_THREAD_IS_TERMINATING);
}

#endif /* RTL_VISTA_H */
