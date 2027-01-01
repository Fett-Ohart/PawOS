/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The two things the TPM driver needs from the firmware
 */

#include <uacpint.h>
#include <uacpi/tables.h>
#include <uacpi/acpi.h>
#include <drivers/pawtpm/pawtpm.h>
#define NDEBUG
#include <debug.h>

NTSTATUS
NTAPI
UacpiNtQueryTpmTable(
    _In_ PIRP Irp,
    _Out_ PULONG_PTR Information)
{
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
    uacpi_table Table;
    NTSTATUS Status = STATUS_BUFFER_TOO_SMALL;

    PAGED_CODE();

    *Information = 0;
    if (uacpi_unlikely_error(uacpi_table_find_by_signature("TPM2", &Table)))
        return STATUS_NOT_FOUND;

    if (Irp->AssociatedIrp.SystemBuffer && Table.hdr->length <= Length)
    {
        *Information = Table.hdr->length;
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Table.ptr, *Information);
        Status = STATUS_SUCCESS;
    }

    uacpi_table_unref(&Table);
    return Status;
}

/* _DSM 6BBF6CAB-5463-4714-B7CD-F0203C0368D4, revision 1, function 1. It answers 0 if all is well. */
NTSTATUS
NTAPI
UacpiNtStartTpm(
    _In_opt_ uacpi_namespace_node *Node)
{
    static const uacpi_u8 Uuid[16] =
    {
        0xAB, 0x6C, 0xBF, 0x6B, 0x63, 0x54, 0x14, 0x47, 0xB7, 0xCD, 0xF0, 0x20, 0x3C, 0x03, 0x68, 0xD4
    };
    uacpi_object *Arguments[4] = { NULL }, *Result = NULL;
    uacpi_object_array Array, Empty = { NULL, 0 };
    NTSTATUS Status = STATUS_IO_DEVICE_ERROR;
    uacpi_data_view View;
    uacpi_u64 Value;
    ULONG Index;

    PAGED_CODE();

    if (!Node)
        return STATUS_INVALID_DEVICE_REQUEST;

    View.const_bytes = Uuid;
    View.length = sizeof(Uuid);
    Arguments[0] = uacpi_object_create_buffer(View);
    Arguments[1] = uacpi_object_create_integer(1);
    Arguments[2] = uacpi_object_create_integer(1);
    Arguments[3] = uacpi_object_create_package(Empty);

    if (Arguments[0] && Arguments[1] && Arguments[2] && Arguments[3])
    {
        Array.objects = Arguments;
        Array.count = RTL_NUMBER_OF(Arguments);
        if (uacpi_likely_success(uacpi_eval(Node, "_DSM", &Array, &Result)) && Result &&
            uacpi_likely_success(uacpi_object_get_integer(Result, &Value)) && Value == 0)
        {
            Status = STATUS_SUCCESS;
        }
    }

    if (Result)
        uacpi_object_unref(Result);
    for (Index = 0; Index < RTL_NUMBER_OF(Arguments); Index++)
    {
        if (Arguments[Index])
            uacpi_object_unref(Arguments[Index]);
    }
    return Status;
}
