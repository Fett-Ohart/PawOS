/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets pawpaths.sys send a file name to its tidy place before it is opened
 */

#include <ntoskrnl.h>
#include <drivers/pawpaths/pathgate.h>

static PPAW_PATH_GATE IopPathGate;

NTSTATUS
NTAPI
PawSetPathGate(
    _In_ PPAW_PATH_GATE Gate)
{
    if (InterlockedCompareExchangePointer((PVOID*)&IopPathGate, (PVOID)Gate, NULL) != NULL)
        return STATUS_ALREADY_REGISTERED;
    return STATUS_SUCCESS;
}

BOOLEAN
NTAPI
IopAskPathGate(
    _In_ PDEVICE_OBJECT Volume,
    _In_opt_ PFILE_OBJECT Folder,
    _In_ PCUNICODE_STRING Name,
    _Out_ PUNICODE_STRING NewName)
{
    PPAW_PATH_GATE Gate = IopPathGate;

    if (Gate == NULL || Name->Length == 0 || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return FALSE;

    if (Folder != NULL)
    {
        /* Only a folder that was opened by its full name says where it is */
        if (Folder->RelatedFileObject != NULL ||
            (Folder->Flags & FO_DIRECT_DEVICE_OPEN) ||
            Folder->FileName.Length < sizeof(WCHAR) ||
            Folder->FileName.Buffer[0] != OBJ_NAME_PATH_SEPARATOR)
        {
            return FALSE;
        }
    }

    return Gate(Volume, Folder ? &Folder->FileName : NULL, Name, NewName);
}
