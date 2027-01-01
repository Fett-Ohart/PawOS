/*
 * PROJECT:     PawOS scheduled tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asking the task service
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <pawtaskc.h>
#include <pseh/pseh2.h>

#ifndef SCHED_E_SERVICE_NOT_RUNNING
#define SCHED_E_SERVICE_NOT_RUNNING ((HRESULT)0x80041315L)
#endif

void __RPC_FAR * __RPC_USER MIDL_user_allocate(SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR *Memory)
{
    if (Memory)
        HeapFree(GetProcessHeap(), 0, Memory);
}

static handle_t
Connect(void)
{
    PWSTR Text = NULL;
    handle_t Binding = NULL;

    if (RpcStringBindingComposeW(NULL, L"ncacn_np", NULL, PAWTASK_PIPE, NULL, &Text) == RPC_S_OK)
    {
        if (RpcBindingFromStringBindingW(Text, &Binding) != RPC_S_OK)
            Binding = NULL;
        RpcStringFreeW(&Text);
    }
    return Binding;
}

static HRESULT
FromStatus(DWORD Status)
{
    switch (Status)
    {
        case RPC_S_SERVER_UNAVAILABLE:
        case RPC_S_UNKNOWN_IF:
        case RPC_S_CALL_FAILED:
        case RPC_S_CALL_FAILED_DNE:
        case EPT_S_NOT_REGISTERED:
            return SCHED_E_SERVICE_NOT_RUNNING;
    }
    return HRESULT_FROM_WIN32(Status);
}

#define CALL(What)                                                      \
    handle_t Binding = Connect();                                       \
    HRESULT hr;                                                         \
                                                                        \
    if (!Binding)                                                       \
        return SCHED_E_SERVICE_NOT_RUNNING;                             \
    _SEH2_TRY                                                           \
    {                                                                   \
        hr = What;                                                      \
    }                                                                   \
    _SEH2_EXCEPT(I_RpcExceptionFilter(_SEH2_GetExceptionCode()))        \
    {                                                                   \
        hr = FromStatus(_SEH2_GetExceptionCode());                      \
    }                                                                   \
    _SEH2_END;                                                          \
    RpcBindingFree(&Binding);                                           \
    return hr

HRESULT
TaskCall_Register(PCWSTR Path, PCWSTR Xml, DWORD Flags, DWORD LogonType, PCWSTR User, PCWSTR Password,
                  PWSTR *ActualPath, DWORD *Line, DWORD *Column)
{
    DWORD Dummy[2];

    if (!Line)
        Line = &Dummy[0];
    if (!Column)
        Column = &Dummy[1];
    *ActualPath = NULL;
    *Line = *Column = 0;
    {
        CALL(TsRegister(Binding, Path, Xml, Flags, LogonType, User, Password, ActualPath, Line, Column));
    }
}

HRESULT
TaskCall_GetXml(PCWSTR Path, PWSTR *Xml)
{
    *Xml = NULL;
    {
        CALL(TsGetXml(Binding, Path, Xml));
    }
}

HRESULT
TaskCall_GetInfo(PCWSTR Path, TS_INFO *Info)
{
    ZeroMemory(Info, sizeof(*Info));
    {
        CALL(TsGetInfo(Binding, Path, Info));
    }
}

HRESULT
TaskCall_Enum(PCWSTR Folder, BOOL Folders, BOOL Hidden, DWORD *Count, TS_NAME **Names)
{
    *Count = 0;
    *Names = NULL;
    {
        CALL(TsEnum(Binding, Folder, Folders, Hidden, Count, Names));
    }
}

HRESULT
TaskCall_CreateFolder(PCWSTR Path)
{
    CALL(TsCreateFolder(Binding, Path));
}

HRESULT
TaskCall_Delete(PCWSTR Path, BOOL Folder)
{
    CALL(TsDelete(Binding, Path, Folder));
}

HRESULT
TaskCall_Enable(PCWSTR Path, BOOL Enable)
{
    CALL(TsEnable(Binding, Path, Enable));
}

HRESULT
TaskCall_Run(PCWSTR Path, PCWSTR Argument, DWORD Flags, GUID *Id)
{
    ZeroMemory(Id, sizeof(*Id));
    {
        CALL(TsRun(Binding, Path, Argument, Flags, Id));
    }
}

HRESULT
TaskCall_EnumRuns(PCWSTR Path, BOOL Hidden, DWORD *Count, TS_RUN **Runs)
{
    *Count = 0;
    *Runs = NULL;
    {
        CALL(TsEnumRuns(Binding, Path, Hidden, Count, Runs));
    }
}

HRESULT
TaskCall_Stop(PCWSTR Path, const GUID *Id)
{
    CALL(TsStop(Binding, Path, (GUID *)Id));
}

void
TaskCall_Free(void *Memory)
{
    MIDL_user_free(Memory);
}

void
TaskCall_FreeNames(DWORD Count, TS_NAME *Names)
{
    if (!Names)
        return;
    while (Count--)
        MIDL_user_free(Names[Count].Name);
    MIDL_user_free(Names);
}

void
TaskCall_FreeRuns(DWORD Count, TS_RUN *Runs)
{
    if (!Runs)
        return;
    while (Count--)
    {
        MIDL_user_free(Runs[Count].Path);
        MIDL_user_free(Runs[Count].Action);
    }
    MIDL_user_free(Runs);
}
