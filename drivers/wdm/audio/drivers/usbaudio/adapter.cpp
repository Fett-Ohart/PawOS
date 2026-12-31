/*
 * PROJECT:     PawOS USB sound driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Starts the driver for each USB sound device, after the HD Audio driver's adapter
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

/* instantiate all GUIDs referenced by the driver in this translation unit */
#include <initguid.h>

#include "device.h"

#define NDEBUG
#include <debug.h>

#define MAX_MINIPORTS 2

/* topology filter pins (see topology.cpp) */
#define TOPO_PIN_WAVEOUT_SOURCE 0
#define TOPO_PIN_WAVEIN_DEST    3

extern "C" DRIVER_INITIALIZE DriverEntry;
static DRIVER_ADD_DEVICE AddDevice;

/*****************************************************************************
 * InstallSubdevice
 *****************************************************************************
 * Creates and registers a port/miniport pair (same shape as the ac97
 * sample adapter).
 */
static
NTSTATUS
InstallSubdevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PCWSTR Name,
    _In_ REFGUID PortClassId,
    _In_ REFGUID MiniportClassId,
    _In_opt_ PFNCREATEMINIPORT MiniportCreate,
    _In_opt_ PUNKNOWN UnknownAdapter,
    _In_opt_ PRESOURCELIST ResourceList,
    _Out_opt_ PUNKNOWN *OutPortUnknown)
{
    NTSTATUS Status;
    PPORT Port;
    PMINIPORT Miniport;

    PAGED_CODE();

    Status = PcNewPort(&Port, PortClassId);
    if (!NT_SUCCESS(Status))
        return Status;

    if (MiniportCreate)
    {
        Status = MiniportCreate((PUNKNOWN *)&Miniport, MiniportClassId,
                                NULL, NonPagedPool);
    }
    else
    {
        Status = PcNewMiniport(&Miniport, MiniportClassId);
    }

    if (!NT_SUCCESS(Status))
    {
        Port->Release();
        return Status;
    }

    Status = Port->Init(DeviceObject, Irp, Miniport, UnknownAdapter, ResourceList);
    if (NT_SUCCESS(Status))
    {
        /* PcRegisterSubdevice takes a non-const PWCHAR but does not modify it */
        Status = PcRegisterSubdevice(DeviceObject, (PWCHAR)Name, Port);

        if (OutPortUnknown && NT_SUCCESS(Status))
        {
            Status = Port->QueryInterface(IID_IUnknown, (PVOID *)OutPortUnknown);
        }
    }

    Miniport->Release();
    Port->Release();

    return Status;
}

/*****************************************************************************
 * StartDevice
 */
static
NTSTATUS
NTAPI
StartDevice(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PRESOURCELIST ResourceList)
{
    PUNKNOWN UnknownCodec = NULL;
    PHDACODEC Codec = NULL;
    PUNKNOWN UnknownWave = NULL;
    PUNKNOWN UnknownTopology = NULL;
    BOOLEAN HasRender;
    NTSTATUS Status;

    PAGED_CODE();

    DPRINT1("USBAUDIO: StartDevice\n");

    /* create and initialize the codec object */
    Status = NewUsbSound(&UnknownCodec, NULL, NonPagedPool);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = UnknownCodec->QueryInterface(IID_IHDACodec, (PVOID *)&Codec);
    if (!NT_SUCCESS(Status))
    {
        UnknownCodec->Release();
        return Status;
    }

    Status = Codec->Init(DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("USBAUDIO: codec initialization failed: 0x%lx\n", Status);
        goto cleanup;
    }

    /* install the topology subdevice */
    Status = InstallSubdevice(DeviceObject,
                              Irp,
                              L"Topology",
                              CLSID_PortTopology,
                              CLSID_PortTopology, /* not used */
                              CreateMiniportTopologyHDA,
                              UnknownCodec,
                              NULL,
                              &UnknownTopology);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("USBAUDIO: failed to install topology subdevice: 0x%lx\n", Status);
        goto cleanup;
    }

    /* install the wave subdevice */
    Status = InstallSubdevice(DeviceObject,
                              Irp,
                              L"Wave",
                              CLSID_PortWaveCyclic,
                              CLSID_PortWaveCyclic, /* not used */
                              CreateMiniportWaveUsb,
                              UnknownCodec,
                              ResourceList,
                              &UnknownWave);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("USBAUDIO: failed to install wave subdevice: 0x%lx\n", Status);
        goto cleanup;
    }

    HasRender = static_cast<CUsbSound *>(Codec)->HasRender();

    /* connect the wave bridge pin to the topology source pin */
    if (HasRender)
    {
        Status = PcRegisterPhysicalConnection(DeviceObject,
                                              UnknownWave,
                                              WAVE_PIN_RENDER_BRIDGE,
                                              UnknownTopology,
                                              TOPO_PIN_WAVEOUT_SOURCE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("USBAUDIO: failed to register physical connection: 0x%lx\n", Status);
            goto cleanup;
        }
    }

    if (Codec->HasCapture())
    {
        Status = PcRegisterPhysicalConnection(DeviceObject,
                                              UnknownTopology,
                                              TOPO_PIN_WAVEIN_DEST,
                                              UnknownWave,
                                              HasRender ? WAVE_PIN_CAPTURE_BRIDGE : 1);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("USBAUDIO: failed to connect the microphone: 0x%lx\n", Status);
            goto cleanup;
        }
    }

    DPRINT1("USBAUDIO: adapter started successfully\n");

cleanup:
    if (UnknownWave)
        UnknownWave->Release();
    if (UnknownTopology)
        UnknownTopology->Release();
    if (Codec)
        Codec->Release();
    if (UnknownCodec)
        UnknownCodec->Release();

    return Status;
}

/*****************************************************************************
 * AddDevice
 */
static
NTSTATUS
NTAPI
AddDevice(
    IN PDRIVER_OBJECT DriverObject,
    IN PDEVICE_OBJECT PhysicalDeviceObject)
{
    PAGED_CODE();

    return PcAddAdapterDevice(DriverObject,
                              PhysicalDeviceObject,
                              (PCPFNSTARTDEVICE)StartDevice,
                              MAX_MINIPORTS,
                              0);
}

/*****************************************************************************
 * DriverEntry
 */
extern "C"
NTSTATUS
NTAPI
DriverEntry(
    IN PDRIVER_OBJECT DriverObject,
    IN PUNICODE_STRING RegistryPathName)
{
    PAGED_CODE();

    DPRINT1("USBAUDIO: DriverEntry\n");

    return PcInitializeAdapterDriver(DriverObject,
                                     RegistryPathName,
                                     (PDRIVER_ADD_DEVICE)AddDevice);
}
