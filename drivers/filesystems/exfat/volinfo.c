/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Name, size and free space of the volume
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

NTSTATUS
ExQueryVolumeInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.QueryVolume.Length, Used = 0, Head, Copy;
    NTSTATUS Status = STATUS_SUCCESS;
    u16 Label[11];
    u8 LabelLength = 0;
    ULONG Free;

    if (Vcb->Dismounted) return STATUS_VOLUME_DISMOUNTED;
    LOCK_EX(Vcb->Core);
    Free = exfat_free_clusters(&Vcb->Vol);
    if (Stack->Parameters.QueryVolume.FsInformationClass == FileFsVolumeInformation)
        exfat_get_label(&Vcb->Vol, Label, &LabelLength);
    UNLOCK(Vcb->Core);

    switch (Stack->Parameters.QueryVolume.FsInformationClass)
    {
        case FileFsVolumeInformation:
        {
            PFILE_FS_VOLUME_INFORMATION Info = Buffer;
            Head = FIELD_OFFSET(FILE_FS_VOLUME_INFORMATION, VolumeLabel);
            if (Length < sizeof(*Info)) return STATUS_INFO_LENGTH_MISMATCH;
            Info->VolumeCreationTime.QuadPart = 0;
            Info->VolumeSerialNumber = Vcb->Vol.serial;
            Info->SupportsObjects = FALSE;
            Info->VolumeLabelLength = LabelLength * sizeof(WCHAR);
            Copy = min(Length - Head, Info->VolumeLabelLength);
            RtlCopyMemory(Info->VolumeLabel, Label, Copy);
            Used = Head + Copy;
            if (Copy < Info->VolumeLabelLength) Status = STATUS_BUFFER_OVERFLOW;
            break;
        }
        case FileFsSizeInformation:
        {
            PFILE_FS_SIZE_INFORMATION Info = Buffer;
            if (Length < sizeof(*Info)) return STATUS_INFO_LENGTH_MISMATCH;
            Info->TotalAllocationUnits.QuadPart = Vcb->Vol.nclu;
            Info->AvailableAllocationUnits.QuadPart = Free;
            Info->SectorsPerAllocationUnit = Vcb->Vol.csize / Vcb->Vol.sect;
            Info->BytesPerSector = Vcb->Vol.sect;
            Used = sizeof(*Info);
            break;
        }
        case FileFsFullSizeInformation:
        {
            PFILE_FS_FULL_SIZE_INFORMATION Info = Buffer;
            if (Length < sizeof(*Info)) return STATUS_INFO_LENGTH_MISMATCH;
            Info->TotalAllocationUnits.QuadPart = Vcb->Vol.nclu;
            Info->CallerAvailableAllocationUnits.QuadPart = Info->ActualAvailableAllocationUnits.QuadPart = Free;
            Info->SectorsPerAllocationUnit = Vcb->Vol.csize / Vcb->Vol.sect;
            Info->BytesPerSector = Vcb->Vol.sect;
            Used = sizeof(*Info);
            break;
        }
        case FileFsDeviceInformation:
        {
            PFILE_FS_DEVICE_INFORMATION Info = Buffer;
            if (Length < sizeof(*Info)) return STATUS_INFO_LENGTH_MISMATCH;
            Info->DeviceType = FILE_DEVICE_DISK;
            Info->Characteristics = Vcb->Target->Characteristics;
            Used = sizeof(*Info);
            break;
        }
        case FileFsAttributeInformation:
        {
            static const WCHAR Name[] = L"exFAT";
            PFILE_FS_ATTRIBUTE_INFORMATION Info = Buffer;
            Head = FIELD_OFFSET(FILE_FS_ATTRIBUTE_INFORMATION, FileSystemName);
            if (Length < sizeof(*Info)) return STATUS_INFO_LENGTH_MISMATCH;
            Info->FileSystemAttributes = FILE_CASE_PRESERVED_NAMES | FILE_UNICODE_ON_DISK | (Vcb->Vol.readonly ? FILE_READ_ONLY_VOLUME : 0);
            Info->MaximumComponentNameLength = EX_NAME_MAX;
            Info->FileSystemNameLength = sizeof(Name) - sizeof(WCHAR);
            Copy = min(Length - Head, Info->FileSystemNameLength);
            RtlCopyMemory(Info->FileSystemName, Name, Copy);
            Used = Head + Copy;
            if (Copy < Info->FileSystemNameLength) Status = STATUS_BUFFER_OVERFLOW;
            break;
        }
        default:
            return STATUS_INVALID_PARAMETER;
    }
    Irp->IoStatus.Information = Used;
    return Status;
}

NTSTATUS
ExSetVolumeInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_FS_LABEL_INFORMATION Info = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.SetVolume.Length;
    NTSTATUS Status;

    if (Stack->Parameters.SetVolume.FsInformationClass != FileFsLabelInformation) return STATUS_INVALID_PARAMETER;
    if (Vcb->Dismounted) return STATUS_VOLUME_DISMOUNTED;
    if (Length < FIELD_OFFSET(FILE_FS_LABEL_INFORMATION, VolumeLabel) ||
        Info->VolumeLabelLength > Length - FIELD_OFFSET(FILE_FS_LABEL_INFORMATION, VolumeLabel)) return STATUS_INFO_LENGTH_MISMATCH;
    if (Info->VolumeLabelLength > 11 * sizeof(WCHAR)) return STATUS_INVALID_VOLUME_LABEL;
    LOCK_EX(Vcb->Lock);
    LOCK_EX(Vcb->Core);
    Status = ExStatus(Vcb, exfat_set_label(&Vcb->Vol, (const u16 *)Info->VolumeLabel, (u8)(Info->VolumeLabelLength / sizeof(WCHAR))));
    if (Status == STATUS_OBJECT_NAME_INVALID) Status = STATUS_INVALID_VOLUME_LABEL;
    UNLOCK(Vcb->Core);
    if (NT_SUCCESS(Status))
    {
        Vcb->Vpb->VolumeLabelLength = (USHORT)Info->VolumeLabelLength;
        RtlCopyMemory(Vcb->Vpb->VolumeLabel, Info->VolumeLabel, Info->VolumeLabelLength);
        ExArmTimer(Vcb);
    }
    UNLOCK(Vcb->Lock);
    return Status;
}
