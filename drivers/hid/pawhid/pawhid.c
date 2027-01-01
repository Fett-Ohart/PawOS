/*
 * PROJECT:     PawOS gadgets that a program feeds
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The piece between hidclass and pawhidbus.sys: it hands everything on
 */

#include <wdm.h>
#include <hidport.h>

DRIVER_INITIALIZE DriverEntry;

static NTSTATUS NTAPI Pass(PDEVICE_OBJECT Device, PIRP Irp)
{
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(((PHID_DEVICE_EXTENSION)Device->DeviceExtension)->NextDeviceObject, Irp);
}

static NTSTATUS NTAPI PassPower(PDEVICE_OBJECT Device, PIRP Irp)
{
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(((PHID_DEVICE_EXTENSION)Device->DeviceExtension)->NextDeviceObject, Irp);
}

static NTSTATUS NTAPI Add(PDRIVER_OBJECT Driver, PDEVICE_OBJECT Device)
{
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI Unload(PDRIVER_OBJECT Driver)
{
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path)
{
    HID_MINIDRIVER_REGISTRATION r = { HID_REVISION, Driver, Path, 0, FALSE };

    Driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = Driver->MajorFunction[IRP_MJ_PNP] =
        Driver->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = Pass;
    Driver->MajorFunction[IRP_MJ_POWER] = PassPower;
    Driver->DriverExtension->AddDevice = Add;
    Driver->DriverUnload = Unload;
    return HidRegisterMinidriver(&r);
}
