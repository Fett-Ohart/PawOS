/*
 * Trusted Platform Module Base Services
 *
 * Copyright 2021 Alex Henrie
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winioctl.h"
#include "tbs.h"
#include "wine/debug.h"
#include <drivers/pawtpm/pawtpm.h>

WINE_DEFAULT_DEBUG_CHANNEL(tbs);

/* PawOS: the work is done by pawtpm.sys, one opened handle of it is one context */

#define CONTEXT_MAGIC 0x53425450

struct context
{
    DWORD magic;
    HANDLE driver;
};

static HANDLE open_driver(void)
{
    /* overlapped, so that a cancel gets through while a command runs */
    return CreateFileW(PAWTPM_PATH, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
}

static TBS_RESULT call_driver(HANDLE driver, DWORD code, const void *in, DWORD in_size, void *out, DWORD out_size, DWORD *returned)
{
    OVERLAPPED overlapped = { 0 };
    DWORD error = ERROR_SUCCESS;

    *returned = 0;
    if (!(overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL))) return TBS_E_INTERNAL_ERROR;
    if (!DeviceIoControl(driver, code, (void *)in, in_size, out, out_size, NULL, &overlapped))
        error = GetLastError();
    if ((error == ERROR_SUCCESS || error == ERROR_IO_PENDING))
        error = GetOverlappedResult(driver, &overlapped, returned, TRUE) ? ERROR_SUCCESS : GetLastError();
    CloseHandle(overlapped.hEvent);

    switch (error)
    {
    case ERROR_SUCCESS:             return TBS_SUCCESS;
    case ERROR_ACCESS_DENIED:       return TPM_E_COMMAND_BLOCKED;
    case ERROR_INSUFFICIENT_BUFFER: return TBS_E_INSUFFICIENT_BUFFER;
    case ERROR_INVALID_USER_BUFFER: return TBS_E_BUFFER_TOO_LARGE;
    case ERROR_INVALID_PARAMETER:   return TBS_E_BAD_PARAMETER;
    case ERROR_OPERATION_ABORTED:   return TBS_E_COMMAND_CANCELED;
    case ERROR_NOT_READY:           return TBS_E_TPM_NOT_FOUND;
    default:                        return TBS_E_IOERROR;
    }
}

static struct context *get_context(TBS_HCONTEXT handle)
{
    struct context *context = handle;
    return context && context->magic == CONTEXT_MAGIC ? context : NULL;
}

TBS_RESULT WINAPI Tbsi_Context_Create(const TBS_CONTEXT_PARAMS *params, TBS_HCONTEXT *out)
{
    const TBS_CONTEXT_PARAMS2 *params2 = (const TBS_CONTEXT_PARAMS2 *)params;
    struct context *context;
    HANDLE driver;

    TRACE("(%p, %p)\n", params, out);

    if (!out) return TBS_E_INVALID_OUTPUT_POINTER;
    *out = NULL;
    if (!params) return TBS_E_BAD_PARAMETER;
    if (params->version != TBS_CONTEXT_VERSION_ONE && params->version != TBS_CONTEXT_VERSION_TWO)
        return TBS_E_INVALID_CONTEXT_PARAM;
    if (params->version == TBS_CONTEXT_VERSION_TWO && !params2->includeTpm12 && !params2->includeTpm20)
        return TBS_E_INVALID_CONTEXT_PARAM;

    /* version one means TPM 1.2, and our driver is for 2.0 */
    if (params->version == TBS_CONTEXT_VERSION_ONE || !params2->includeTpm20)
        return TBS_E_TPM_NOT_FOUND;

    if ((driver = open_driver()) == INVALID_HANDLE_VALUE) return TBS_E_TPM_NOT_FOUND;
    if (!(context = HeapAlloc(GetProcessHeap(), 0, sizeof(*context))))
    {
        CloseHandle(driver);
        return TBS_E_INTERNAL_ERROR;
    }
    context->magic = CONTEXT_MAGIC;
    context->driver = driver;
    *out = context;
    return TBS_SUCCESS;
}

TBS_RESULT WINAPI Tbsip_Context_Close(TBS_HCONTEXT handle)
{
    struct context *context = get_context(handle);

    TRACE("(%p)\n", handle);

    if (!context) return TBS_E_INVALID_CONTEXT;
    context->magic = 0;
    CloseHandle(context->driver);
    HeapFree(GetProcessHeap(), 0, context);
    return TBS_SUCCESS;
}

TBS_RESULT WINAPI Tbsip_Submit_Command(TBS_HCONTEXT handle, TBS_COMMAND_LOCALITY locality, TBS_COMMAND_PRIORITY priority,
                                       const BYTE *command, UINT32 command_size, BYTE *result, UINT32 *result_size)
{
    struct context *context = get_context(handle);
    TBS_RESULT ret;
    DWORD returned;

    TRACE("(%p, %u, %u, %p, %u, %p, %p)\n", handle, locality, priority, command, command_size, result, result_size);

    if (!context) return TBS_E_INVALID_CONTEXT;
    if (!result || !result_size) return TBS_E_INVALID_OUTPUT_POINTER;
    if (!command || !command_size || locality != TBS_COMMAND_LOCALITY_ZERO) return TBS_E_BAD_PARAMETER;
    if (command_size > PAWTPM_MAX_COMMAND) return TBS_E_BUFFER_TOO_LARGE;

    ret = call_driver(context->driver, IOCTL_PAWTPM_SUBMIT, command, command_size, result, *result_size, &returned);
    if (ret == TBS_SUCCESS) *result_size = returned;
    return ret;
}

TBS_RESULT WINAPI Tbsip_Cancel_Commands(TBS_HCONTEXT handle)
{
    struct context *context = get_context(handle);
    DWORD returned;

    TRACE("(%p)\n", handle);

    if (!context) return TBS_E_INVALID_CONTEXT;
    return call_driver(context->driver, IOCTL_PAWTPM_CANCEL, NULL, 0, NULL, 0, &returned);
}

TBS_RESULT WINAPI Tbsi_GetDeviceInfo(UINT32 size, void *out)
{
    TPM_DEVICE_INFO *info = out;
    PAWTPM_INFO paw;
    TBS_RESULT ret;
    HANDLE driver;
    DWORD returned;

    TRACE("(%u, %p)\n", size, out);

    if (!info) return TBS_E_INVALID_OUTPUT_POINTER;
    if (size < sizeof(*info)) return TBS_E_BAD_PARAMETER;

    if ((driver = open_driver()) == INVALID_HANDLE_VALUE) return TBS_E_TPM_NOT_FOUND;
    ret = call_driver(driver, IOCTL_PAWTPM_INFO, NULL, 0, &paw, sizeof(paw), &returned);
    CloseHandle(driver);
    if (ret != TBS_SUCCESS) return ret;

    info->structVersion = 1;
    info->tpmVersion = TPM_VERSION_20;
    info->tpmInterfaceType = TPM_IFTYPE_HW;
    info->tpmImpRevision = 0;
    return TBS_SUCCESS;
}

/* "Ask at the next start whether the TPM may be cleared": no such screen in PawOS */
TBS_RESULT WINAPI Tbsi_Physical_Presence_Command(TBS_HCONTEXT handle, const BYTE *input, UINT32 input_size, BYTE *output, UINT32 *output_size)
{
    FIXME("(%p, %p, %u, %p, %p) stub\n", handle, input, input_size, output, output_size);
    return get_context(handle) ? TBS_E_PPI_NOT_SUPPORTED : TBS_E_INVALID_CONTEXT;
}

/* The list of what was measured at the start, our loader doesn't keep it */
TBS_RESULT WINAPI Tbsi_Get_TCG_Log(TBS_HCONTEXT handle, BYTE *output, UINT32 *output_size)
{
    FIXME("(%p, %p, %p) stub\n", handle, output, output_size);
    return get_context(handle) ? TBS_E_NO_EVENT_LOG : TBS_E_INVALID_CONTEXT;
}

TBS_RESULT WINAPI Tbsi_Get_TCG_Log_Ex(UINT32 type, BYTE *output, UINT32 *output_size)
{
    FIXME("(%u, %p, %p) stub\n", type, output, output_size);
    return TBS_E_NO_EVENT_LOG;
}

/* PawOS doesn't take the TPM into possession, so there is no such password */
TBS_RESULT WINAPI Tbsi_Get_OwnerAuth(TBS_HCONTEXT handle, UINT32 type, BYTE *output, UINT32 *output_size)
{
    TRACE("(%p, %u, %p, %p)\n", handle, type, output, output_size);
    return get_context(handle) ? TBS_E_OWNERAUTH_NOT_FOUND : TBS_E_INVALID_CONTEXT;
}

/* A number that never changes and that every program could read: a tracking number, so no */
HRESULT WINAPI GetDeviceIDString(WCHAR *out, UINT32 size, UINT32 *used, BOOL *tpm)
{
    FIXME("(%p, %u, %p, %p) stub\n", out, size, used, tpm);
    return E_NOTIMPL;
}
