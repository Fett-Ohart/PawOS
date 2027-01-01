/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets the file guard look at a program before it is loaded
 */

#include <ntoskrnl.h>
#include <drivers/pawguard/pawgate.h>
#include <drivers/pawguard/pawseal.h>

/* The Shield seals it once it is set */
DATA_SEG(PAWSEAL_SECTION) static PPAW_IMAGE_GATE MiImageGate = NULL;

NTSTATUS
NTAPI
PawSetImageGate(
    _In_ PPAW_IMAGE_GATE Gate)
{
    /* Looked at first: once it is sealed, even a write that changes nothing would be stopped */
    if (MiImageGate != NULL ||
        InterlockedCompareExchangePointer((PVOID*)&MiImageGate, (PVOID)Gate, NULL) != NULL)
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

    return Gate(FileObject, FALSE);
}

/* Every time, also if the image is still in memory: it may have been let in as a program, and that
   says nothing about letting it into the kernel. */
NTSTATUS
NTAPI
MiAskDriverGate(
    _In_ HANDLE FileHandle)
{
    PPAW_IMAGE_GATE Gate = MiImageGate;
    PFILE_OBJECT FileObject;
    NTSTATUS Status;

    PAGED_CODE();

    if (Gate == NULL)
        return STATUS_SUCCESS;

    Status = ObReferenceObjectByHandle(FileHandle,
                                       0,
                                       IoFileObjectType,
                                       KernelMode,
                                       (PVOID*)&FileObject,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = Gate(FileObject, TRUE);
    ObDereferenceObject(FileObject);
    return Status;
}
