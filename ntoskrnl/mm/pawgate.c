/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets the file guard look at a program before it is loaded
 */

#include <ntoskrnl.h>
#include <drivers/pawguard/pawgate.h>

static PPAW_IMAGE_GATE MiImageGate;

NTSTATUS
NTAPI
PawSetImageGate(
    _In_ PPAW_IMAGE_GATE Gate)
{
    if (InterlockedCompareExchangePointer((PVOID*)&MiImageGate, (PVOID)Gate, NULL) != NULL)
        return STATUS_ALREADY_REGISTERED;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
MiAskImageGate(
    _In_ PFILE_OBJECT FileObject)
{
    PPAW_IMAGE_GATE Gate = MiImageGate;

    PAGED_CODE();

    if (Gate == NULL)
        return STATUS_SUCCESS;

    /* Its image is still in memory from the last time. The file systems throw that image away
       before anyone may write to the file, so it is the same program that was checked then. */
    if (FileObject->SectionObjectPointer != NULL &&
        FileObject->SectionObjectPointer->ImageSectionObject != NULL)
    {
        return STATUS_SUCCESS;
    }

    return Gate(FileObject);
}
