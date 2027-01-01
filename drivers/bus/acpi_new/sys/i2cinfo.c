/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tells the I2C HID driver where its device sits
 *
 * Windows hands connections out through its resource hub. PawOS has none, so the
 * driver asks here and gets the controller itself.
 */

#include <uacpint.h>
#include "../../../i2c/pawi2c.h"
#define NDEBUG
#include <debug.h>

typedef struct _UACPINT_I2C_SEARCH
{
    uacpi_namespace_node   *Node;
    uacpi_namespace_node   *Controller;
    PPAWACPI_I2C_CONNECTION Connection;
    uacpi_namespace_node   *Gpio;
    USHORT                  Pin;
    BOOLEAN                 PinLow;
    ULONGLONG               Registers;
    ULONG                   RegistersLength;
} UACPINT_I2C_SEARCH, *PUACPINT_I2C_SEARCH;

static
uacpi_iteration_decision
UacpiNtI2cResource(
    _In_ void *User,
    _In_ uacpi_resource *Resource)
{
    PUACPINT_I2C_SEARCH Search = User;
    uacpi_resource_i2c_connection *I2c = &Resource->i2c_connection;
    uacpi_resource_gpio_connection *Gpio = &Resource->gpio_connection;

    /* The line it calls with */
    if (Resource->type == UACPI_RESOURCE_TYPE_GPIO_CONNECTION && Gpio->type == UACPI_GPIO_CONNECTION_INTERRUPT &&
        !Search->Gpio && Gpio->pin_table_length && Gpio->source.string && Gpio->source.length &&
        Gpio->intr.polarity != UACPI_POLARITY_ACTIVE_BOTH)
    {
        uacpi_namespace_node_resolve_from_aml_namepath(Search->Node, Gpio->source.string, &Search->Gpio);
        Search->Pin = Gpio->pin_table[0];
        Search->PinLow = Gpio->intr.polarity == UACPI_POLARITY_ACTIVE_LOW;
        return UACPI_ITERATION_DECISION_CONTINUE;
    }

    if (Search->Controller || Resource->type != UACPI_RESOURCE_TYPE_SERIAL_I2C_CONNECTION ||
        !I2c->common.source.string || !I2c->common.source.length)
    {
        return UACPI_ITERATION_DECISION_CONTINUE;
    }

    uacpi_namespace_node_resolve_from_aml_namepath(Search->Node, I2c->common.source.string, &Search->Controller);
    Search->Connection->Address = I2c->slave_address;
    Search->Connection->Speed = I2c->connection_speed;
    Search->Connection->TenBit = I2c->addressing_mode != 0;
    return UACPI_ITERATION_DECISION_CONTINUE;
}

static
uacpi_iteration_decision
UacpiNtGpioResource(
    _In_ void *User,
    _In_ uacpi_resource *Resource)
{
    PUACPINT_I2C_SEARCH Search = User;

    if (Resource->type == UACPI_RESOURCE_TYPE_FIXED_MEMORY32)
    {
        Search->Registers = Resource->fixed_memory32.address;
        Search->RegistersLength = Resource->fixed_memory32.length;
    }
    else if (Resource->type == UACPI_RESOURCE_TYPE_MEMORY32)
    {
        Search->Registers = Resource->memory32.minimum;
        Search->RegistersLength = Resource->memory32.length;
    }
    else
    {
        return UACPI_ITERATION_DECISION_CONTINUE;
    }

    return UACPI_ITERATION_DECISION_BREAK;
}

/* AMD's pins have a register each, with the level in bit 16. Reading it changes nothing */
static
VOID
UacpiNtI2cLine(
    _Inout_ PUACPINT_I2C_SEARCH Search)
{
    static const uacpi_char *const Amd[] = { "AMDI0030", "AMDI0031", "AMD0030", NULL };

    if (!Search->Gpio || !uacpi_device_matches_pnp_id(Search->Gpio, Amd))
        return;

    uacpi_for_each_device_resource(Search->Gpio, "_CRS", UacpiNtGpioResource, Search);
    if (!Search->Registers || (Search->Pin + 1u) * sizeof(ULONG) > Search->RegistersLength)
        return;

    Search->Connection->LineRegister = Search->Registers + Search->Pin * sizeof(ULONG);
    Search->Connection->LineMask = 1 << 16;
    Search->Connection->LineLow = Search->PinLow;
}

/* _DSM 3CDFF6F7-4267-4555-AD05-B30A3D8938DE, revision 1, function 1 */
static
VOID
UacpiNtI2cHidDescriptor(
    _In_ uacpi_namespace_node *Node,
    _Inout_ PPAWACPI_I2C_CONNECTION Connection)
{
    static const uacpi_u8 Uuid[16] =
    {
        0xF7, 0xF6, 0xDF, 0x3C, 0x67, 0x42, 0x55, 0x45, 0xAD, 0x05, 0xB3, 0x0A, 0x3D, 0x89, 0x38, 0xDE
    };
    uacpi_object *Arguments[4] = { NULL }, *Result = NULL;
    uacpi_object_array Array, Empty = { NULL, 0 };
    uacpi_data_view View;
    uacpi_u64 Value;
    ULONG Index;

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
            uacpi_likely_success(uacpi_object_get_integer(Result, &Value)))
        {
            Connection->HidDescriptor = (USHORT)Value;
            Connection->HasHidDescriptor = TRUE;
        }
    }

    if (Result)
        uacpi_object_unref(Result);
    for (Index = 0; Index < RTL_NUMBER_OF(Arguments); Index++)
    {
        if (Arguments[Index])
            uacpi_object_unref(Arguments[Index]);
    }
}

/* The device object drivers of the controller stand on, referenced */
static
PDEVICE_OBJECT
UacpiNtReferenceNodeDevice(
    _In_ PUACPINT_FDO Fdo,
    _In_ uacpi_namespace_node *Node)
{
    PDEVICE_OBJECT Device = NULL;
    PLIST_ENTRY Entry;

    ExAcquireFastMutex(&Fdo->ChildLock);

    for (Entry = Fdo->ChildList.Flink; !Device && Entry != &Fdo->ChildList; Entry = Entry->Flink)
    {
        PUACPINT_PDO Pdo = CONTAINING_RECORD(Entry, UACPINT_PDO, Link);

        if (Pdo->Node == Node && Pdo->Started)
            Device = Pdo->Shared.Self;
    }

    for (Entry = Fdo->FilterList.Flink; !Device && Entry != &Fdo->FilterList; Entry = Entry->Flink)
    {
        PUACPINT_FLT Filter = CONTAINING_RECORD(Entry, UACPINT_FLT, Link);

        if (Filter->Node == Node)
            Device = Filter->ForeignPdo;
    }

    if (Device)
        ObReferenceObject(Device);
    ExReleaseFastMutex(&Fdo->ChildLock);
    return Device;
}

NTSTATUS
NTAPI
UacpiNtQueryI2cConnection(
    _In_opt_ uacpi_namespace_node *Node,
    _In_ PIRP Irp,
    _Out_ PULONG_PTR Information)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PPAWACPI_I2C_CONNECTION Connection = Irp->AssociatedIrp.SystemBuffer;
    UACPINT_I2C_SEARCH Search = { 0 };

    PAGED_CODE();

    *Information = 0;
    if (!Node || !GlobalAcpiFdo)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (!Connection || IoStack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(*Connection))
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(Connection, sizeof(*Connection));
    Search.Node = Node;
    Search.Connection = Connection;
    uacpi_for_each_device_resource(Node, "_CRS", UacpiNtI2cResource, &Search);
    if (!Search.Controller)
        return STATUS_NOT_FOUND;

    Connection->Controller = UacpiNtReferenceNodeDevice(GlobalAcpiFdo, Search.Controller);
    if (!Connection->Controller)
        return STATUS_DEVICE_NOT_READY;

    UacpiNtI2cHidDescriptor(Node, Connection);
    UacpiNtI2cLine(&Search);
    *Information = sizeof(*Connection);
    return STATUS_SUCCESS;
}
