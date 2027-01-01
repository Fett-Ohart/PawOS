/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     advapi32.dll Event tracing stubs
 * COPYRIGHT:   Copyright 2017 Mark Jansen (mark.jansen@reactos.org)
 */

#include <advapi32.h>
#include <wmistr.h>
#include <evntrace.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);


TRACEHANDLE
WINAPI
OpenTraceA(IN PEVENT_TRACE_LOGFILEA Logfile)
{
    UNIMPLEMENTED;
    SetLastError(ERROR_ACCESS_DENIED);
    return INVALID_PROCESSTRACE_HANDLE;
}

TRACEHANDLE
WINAPI
OpenTraceW(IN PEVENT_TRACE_LOGFILEW Logfile)
{
    UNIMPLEMENTED;
    SetLastError(ERROR_ACCESS_DENIED);
    return INVALID_PROCESSTRACE_HANDLE;
}

ULONG
WINAPI
ProcessTrace(IN PTRACEHANDLE HandleArray,
             IN ULONG HandleCount,
             IN LPFILETIME StartTime,
             IN LPFILETIME EndTime)
{
    UNIMPLEMENTED;
    return ERROR_NOACCESS;
}

ULONG
WINAPI
CloseTrace(IN TRACEHANDLE TraceHandle)
{
    /* OpenTrace never hands out a handle, so there is none to close */
    TRACE("(%I64x)\n", TraceHandle);
    return ERROR_INVALID_HANDLE;
}

ULONG
WINAPI
EnableTraceEx2(TRACEHANDLE TraceHandle,
               LPCGUID ProviderId,
               ULONG ControlCode,
               UCHAR Level,
               ULONGLONG MatchAnyKeyword,
               ULONGLONG MatchAllKeyword,
               ULONG Timeout,
               PENABLE_TRACE_PARAMETERS EnableParameters)
{
    /* Sessions start, but they don't record anything yet (see EtwStartTraceW) */
    FIXME("(%I64x, %s, %lu) stub\n", TraceHandle, wine_dbgstr_guid(ProviderId), ControlCode);
    return ERROR_SUCCESS;
}

ULONG
WINAPI
TraceSetInformation(TRACEHANDLE TraceHandle,
                    TRACE_INFO_CLASS InformationClass,
                    PVOID TraceInformation,
                    ULONG InformationLength)
{
    FIXME("(%I64x, %d, %p, %lu) stub\n", TraceHandle, InformationClass, TraceInformation, InformationLength);
    return ERROR_NOT_SUPPORTED;
}
