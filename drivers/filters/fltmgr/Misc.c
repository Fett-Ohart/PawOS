/*
 * PROJECT:         Filesystem Filter Manager
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            drivers/filters/fltmgr/Misc.c
 * PURPOSE:         Uncataloged functions
 * PROGRAMMERS:     Ged Murphy (gedmurphy@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include "fltmgr.h"
#include "fltmgrint.h"

#define NDEBUG
#include <debug.h>


/* DATA *********************************************************************/




/* EXPORTED FUNCTIONS ******************************************************/

NTSTATUS
FLTAPI
FltBuildDefaultSecurityDescriptor(
    _Outptr_ PSECURITY_DESCRIPTOR *SecurityDescriptor,
    _In_ ACCESS_MASK DesiredAccess
)
{
    UNREFERENCED_PARAMETER(DesiredAccess);
    *SecurityDescriptor = NULL;
    return 0;
}

VOID
FLTAPI
FltFreeSecurityDescriptor(
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor
)
{
    UNREFERENCED_PARAMETER(SecurityDescriptor);
}

NTSTATUS
FLTAPI
FltGetDiskDeviceObject(
    _In_ PFLT_VOLUME Volume,
    _Outptr_ PDEVICE_OBJECT *DiskDeviceObject
)
{
    UNREFERENCED_PARAMETER(Volume);
    UNREFERENCED_PARAMETER(DiskDeviceObject);
    return 0;
}

NTSTATUS
FLTAPI
FltGetFileNameInformationUnsafe(
    _In_ PFILE_OBJECT FileObject,
    _In_opt_ PFLT_INSTANCE Instance,
    _In_ FLT_FILE_NAME_OPTIONS NameOptions,
    _Outptr_ PFLT_FILE_NAME_INFORMATION *FileNameInformation)
{
    UNREFERENCED_PARAMETER(FileObject);
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(NameOptions);
    *FileNameInformation = NULL;
    return 0;
}

NTSTATUS
FLTAPI
FltGetFileNameInformation(
    _In_ PFLT_CALLBACK_DATA CallbackData,
    _In_ FLT_FILE_NAME_OPTIONS NameOptions,
    _Outptr_ PFLT_FILE_NAME_INFORMATION *FileNameInformation)
{
    UNREFERENCED_PARAMETER(CallbackData);
    UNREFERENCED_PARAMETER(NameOptions);
    *FileNameInformation = NULL;
    return 0;
}

NTSTATUS
FLTAPI
FltGetDestinationFileNameInformation(
    _In_ PFLT_INSTANCE Instance,
    _In_ PFILE_OBJECT FileObject,
    _In_opt_ HANDLE RootDirectory,
    _In_reads_bytes_(FileNameLength) PWSTR FileName,
    _In_ ULONG FileNameLength,
    _In_ FLT_FILE_NAME_OPTIONS NameOptions,
    _Outptr_ PFLT_FILE_NAME_INFORMATION *RetFileNameInformation)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(FileObject);
    UNREFERENCED_PARAMETER(RootDirectory);
    UNREFERENCED_PARAMETER(FileName);
    UNREFERENCED_PARAMETER(FileNameLength);
    UNREFERENCED_PARAMETER(NameOptions);
    *RetFileNameInformation = NULL;
    return 0;
}

VOID
FLTAPI
FltReleaseFileNameInformation(
    _In_ PFLT_FILE_NAME_INFORMATION FileNameInformation)
{
    UNREFERENCED_PARAMETER(FileNameInformation);
}

/* Splits "\folder\name.ext:stream:type" into pieces. Nothing is copied, the pieces point into FileName. */
NTSTATUS
FLTAPI
FltParseFileName(
    _In_ PCUNICODE_STRING FileName,
    _Inout_opt_ PUNICODE_STRING Extension,
    _Inout_opt_ PUNICODE_STRING Stream,
    _Inout_opt_ PUNICODE_STRING FinalComponent
)
{
    USHORT Length, Start, End, Dot, i;

    PAGED_CODE();

    if (Extension)
        RtlInitEmptyUnicodeString(Extension, NULL, 0);
    if (Stream)
        RtlInitEmptyUnicodeString(Stream, NULL, 0);
    if (FinalComponent)
        RtlInitEmptyUnicodeString(FinalComponent, NULL, 0);

    if (!FileName || (FileName->Length && !FileName->Buffer))
        return STATUS_INVALID_PARAMETER;

    Length = FileName->Length / sizeof(WCHAR);

    for (Start = Length; Start > 0; Start--)
    {
        if (FileName->Buffer[Start - 1] == L'\\')
            break;
    }

    for (End = Start; End < Length; End++)
    {
        if (FileName->Buffer[End] == L':')
            break;
    }

    Dot = End;
    for (i = Start; i < End; i++)
    {
        if (FileName->Buffer[i] == L'.')
            Dot = i;
    }

    if (Extension && Dot + 1 < End)
    {
        Extension->Buffer = &FileName->Buffer[Dot + 1];
        Extension->Length = Extension->MaximumLength = (End - Dot - 1) * sizeof(WCHAR);
    }

    if (Stream && End < Length)
    {
        Stream->Buffer = &FileName->Buffer[End];
        Stream->Length = Stream->MaximumLength = (Length - End) * sizeof(WCHAR);
    }

    if (FinalComponent && Start < End)
    {
        FinalComponent->Buffer = &FileName->Buffer[Start];
        FinalComponent->Length = FinalComponent->MaximumLength = (End - Start) * sizeof(WCHAR);
    }

    return STATUS_SUCCESS;
}
