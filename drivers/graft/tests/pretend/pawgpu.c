/*
 * pawgpu: a pretend NVIDIA card for QEMU, to try Nouveau's start and clean-up without a real one. Ours, GPL-2.0-or-later.
 *
 * Without work=on it isn't an imitation of a card: it has the right number on the door, a clock, memory, and registers that remember what was
 * written. Nothing in it computes or draws. Whatever Nouveau waits for beyond that never comes, and that is a test too.
 *
 *   -device pawgpu[,chip=0x167000a1][,id=0x1f91][,rom=FILE][,dies=N][,work=on[,screen=on]][,trace=FILE]
 *
 * work: it also takes orders, see pawgpu_work.h. Start Nouveau with NvGspRm=0 and NVIDIA's firmware files (acr, gr, sec2) then.
 * screen: and it has an HDMI socket with a monitor, see pawgpu_screen.h. Give it a BIOS that says so: rom.py OUT screen.
 * dies: after so many register accesses the card is gone, every read says all ones, as when a real one falls off its bus.
 */
#include "qemu/osdep.h"
#include <sys/mman.h>
#include "qemu/units.h"
#include "qemu/timer.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/msi.h"
#include "hw/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/bitbang_i2c.h"
#include "hw/display/i2c-ddc.h"
#include "ui/console.h"
#include "migration/vmstate.h"
#include "qom/object.h"

#define TYPE_PAWGPU "pawgpu"
OBJECT_DECLARE_SIMPLE_TYPE(PawGpu, PAWGPU)

#define REGS (16 * MiB)
#define VRAM (4 * GiB) /* only what gets written takes up room */
#define PROM 0x300000
#define PRAMIN 0x700000
#define CHANNELS 512

typedef struct Falcon { /* one of the card's small helper processors */
    uint32_t at, memory[3], port[3][8]; /* 0 its program, 1 its data, 2 the mailbox next to it */
    uint8_t *data, *mail;
    bool running;
} Falcon;

typedef struct Chan {
    uint32_t class[8], m[8][0x1000], host[0x40];
    uint64_t piece; /* where in a list of orders it waits */
    uint32_t left;
    bool waits;
} Chan;

struct PawGpu {
    PCIDevice pci;
    MemoryRegion bar0, bar1, bar3, io;
    uint32_t chip, dies;
    uint16_t id;
    char *rom, *trace;
    uint8_t bios[1 * MiB];
    uint8_t *regs, *vram;
    bool work, screen, pulled;
    Falcon falcon[5];
    Chan *chan[CHANNELS];
    QEMUTimer *again;
    uint32_t lines_up, allowed, fifo_says;
    uint64_t wpr[2], orders, sent, drawn;
    uint64_t count, lines;
    QemuConsole *con;
    I2CSlave *monitor;
    QEMUTimer *frames;
    bitbang_i2c_interface bits;
    int wire, question;
    uint32_t lists[80], got[80], asks, changed, head_says[7], place[8], pointer[4], layer[8][0x400 / 4], layer_changes;
    bool answered, asleep;
    int64_t frame_at;
    FILE *log;
};

static uint8_t *place(PawGpu *g, hwaddr a)
{
    if (a >= PRAMIN && a < PRAMIN + MiB) { /* a movable window onto the card's memory */
        uint32_t base = ldl_le_p(g->regs + 0x1700);
        return g->vram + ((((uint64_t)(base & 0xffffff) << 16) + a - PRAMIN) % VRAM);
    }
    return g->regs + a;
}

/*
 * asleep=on: a card that can sleep, as in a laptop. The PC's BIOS wakes it at the start; "qom-set PATH nap on" puts it
 * to sleep again. Waking wipes its addresses, as real cards may do.
 */
static bool sleeps(PawGpu *g)
{
    return g->asleep && pci_get_word(g->pci.config + 0x60 + PCI_PM_CTRL) & PCI_PM_CTRL_STATE_MASK;
}

static void pawgpu_config(PCIDevice *pci, uint32_t at, uint32_t v, int n)
{
    PawGpu *g = PAWGPU(pci);
    bool was = sleeps(g);
    int i;

    pci_default_write_config(pci, at, v, n);
    if (was && !sleeps(g)) {
        pci_default_write_config(pci, PCI_COMMAND, 0, 2);
        for (i = 0; i < 6; i++) {
            pci_default_write_config(pci, PCI_BASE_ADDRESS_0 + i * 4, 0, 4);
        }
    }
}

static bool nap_get(Object *o, Error **e)
{
    return sleeps(PAWGPU(o));
}
static void nap_set(Object *o, bool on, Error **e)
{
    PawGpu *g = PAWGPU(o);
    if (g->asleep && on) {
        pci_word_test_and_set_mask(g->pci.config + 0x60 + PCI_PM_CTRL, PCI_PM_CTRL_STATE_MASK);
    }
}

static uint32_t screen_says(PawGpu *g);
#include "pawgpu_work.h"
#include "pawgpu_screen.h"

static uint64_t pawgpu_read(void *o, hwaddr a, unsigned size)
{
    PawGpu *g = o;
    uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), v;

    if (sleeps(g) || (g->dies && ++g->count > g->dies)) {
        v = ~0ull >> (64 - size * 8);
    } else if (screen_read(g, a, &v) || (g->work && work_read(g, a, &v))) {
        /* answered */
    } else if (a >= PROM && a + size <= PROM + sizeof(g->bios)) {
        v = ldn_le_p(g->bios + a - PROM, size);
    } else {
        switch (a) {
        case 0x000000: v = g->chip; break;
        case 0x009400: v = ns & 0xffffffe0; break;           /* the card's clock, low and high */
        case 0x009410: v = ns >> 32; break;
        case 0xbb0080: v = ns & 0xffffffe0; break;           /* the same clock, on the page a program may see */
        case 0xbb0084: v = ns >> 32; break;
        case 0x002004: v = 1; break;                         /* one feeder for one list of work, 512 channels */
        case 0x002008: v = 512; break;
        case 0x002390: v = 1; break;
        case 0x020460: v = 0x20000000 | 47 << 8; break;      /* 47 degrees */
        case 0x021c04: v = 1; break;                         /* no screens on it */
        case 0x022700: v = 0x80000000 | 0x13 << 2 | 3; break; /* its only engine: one that copies memory */
        case 0x022704: v = 0x80000000 | 0x104000 | 1; break;
        case 0x022708: v = 0x20 | 0x10 | 2; break;
        case 0xb83010: case 0xb83030: v = 0x40000100; break; /* room for 256 page faults */
        case 0x118128: v = 1; break;                         /* its own start-up program has run */
        case 0x118234: v = 0xff; break;
        case 0x100ce0: v = 4 << 4 | 10; break;              /* 4 GB of memory: 4 times 2 to the 10th MB */
        default: v = ldn_le_p(place(g, a), size);
        }
    }
    if (g->log && g->lines++ < 2000000) {
        fprintf(g->log, "R %06x %08x\n", (unsigned)a, (unsigned)v);
    }
    return v;
}

static void pawgpu_write(void *o, hwaddr a, uint64_t v, unsigned size)
{
    PawGpu *g = o;

    if (g->log && g->lines++ < 2000000) {
        fprintf(g->log, "W %06x %08x\n", (unsigned)a, (unsigned)v);
    }
    if (sleeps(g) || (g->dies && ++g->count > g->dies)) {
        return;
    }
    if (a == 0xb830b0) {
        v &= 0x7fffffff; /* "forget the old page tables", and at once it's done */
    }
    if (a != 4 && !(a >= PROM && a < PROM + sizeof(g->bios))) {
        if (g->screen) {
            screen_keep(g);
        }
        stn_le_p(place(g, a), size, v);
        if (g->work) {
            work_write(g, a, v);
            screen_write(g, a, v);
        }
    }
}

static const MemoryRegionOps pawgpu_ops = {
    .read = pawgpu_read, .write = pawgpu_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 }, .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static void pawgpu_realize(PCIDevice *pci, Error **errp)
{
    PawGpu *g = PAWGPU(pci);
    Object *o = OBJECT(g);

    pci_config_set_device_id(pci->config, g->id);
    pci_config_set_interrupt_pin(pci->config, 1);
    memory_region_init_io(&g->bar0, o, &pawgpu_ops, g, "pawgpu-registers", REGS);
    g->regs = g_malloc0(REGS);
    g->vram = mmap(NULL, VRAM, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (g->vram == MAP_FAILED) {
        error_setg(errp, "pawgpu: no room for the card's memory");
        return;
    }
    if (g->work) {
        memory_region_init_io(&g->bar1, o, &bar1_ops, g, "pawgpu-bar1", 256 * MiB);
        memory_region_init_io(&g->bar3, o, &bar2_ops, g, "pawgpu-bar3", 32 * MiB);
        work_start(g);
        if (g->screen) {
            pci_config_set_class(pci->config, PCI_CLASS_DISPLAY_OTHER);
            screen_start(g);
        }
    } else {
        memory_region_init_ram(&g->bar1, o, "pawgpu-bar1", 256 * MiB, &error_fatal);
        memory_region_init_ram(&g->bar3, o, "pawgpu-bar3", 32 * MiB, &error_fatal);
    }
    memory_region_init_io(&g->io, o, &pawgpu_ops, g, "pawgpu-ports", 128);
    pci_register_bar(pci, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &g->bar0);
    pci_register_bar(pci, 1, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH, &g->bar1);
    pci_register_bar(pci, 3, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH, &g->bar3);
    pci_register_bar(pci, 5, PCI_BASE_ADDRESS_SPACE_IO, &g->io);
    if (msi_init(pci, 0x68, 1, true, false, errp)) {
        return;
    }
    if (g->asleep) {
        if (pci_add_capability(pci, PCI_CAP_ID_PM, 0x60, PCI_PM_SIZEOF, errp) < 0) {
            return;
        }
        pci_set_word(pci->config + 0x60 + PCI_PM_PMC, 3);
        pci_set_word(pci->config + 0x60 + PCI_PM_CTRL, 3);
        pci_set_word(pci->wmask + 0x60 + PCI_PM_CTRL, PCI_PM_CTRL_STATE_MASK);
    }
    if (g->rom) {
        g_autofree char *data = NULL;
        gsize n;
        if (!g_file_get_contents(g->rom, &data, &n, NULL) || n > sizeof(g->bios)) {
            error_setg(errp, "pawgpu: can't use %s", g->rom);
            return;
        }
        memcpy(g->bios, data, n);
    }
    if (g->trace) {
        g->log = fopen(g->trace, "w");
    }
}

static void pawgpu_exit(PCIDevice *pci)
{
    PawGpu *g = PAWGPU(pci);
    msi_uninit(pci);
    if (g->work) {
        timer_free(g->again);
        if (g->screen) {
            timer_free(g->frames);
            graphic_console_close(g->con);
        }
    }
    munmap(g->vram, VRAM);
    g_free(g->regs);
    if (g->log) {
        fclose(g->log);
    }
}

static const VMStateDescription pawgpu_state = {
    .name = TYPE_PAWGPU, .version_id = 1, .minimum_version_id = 1,
    .fields = (VMStateField[]) { VMSTATE_PCI_DEVICE(pci, PawGpu), VMSTATE_END_OF_LIST() },
};

static Property pawgpu_properties[] = {
    DEFINE_PROP_UINT32("chip", PawGpu, chip, 0x167000a1), /* TU117, a GTX 1650 */
    DEFINE_PROP_UINT16("id", PawGpu, id, 0x1f91),
    DEFINE_PROP_UINT32("dies", PawGpu, dies, 0),
    DEFINE_PROP_BOOL("asleep", PawGpu, asleep, false),
    DEFINE_PROP_BOOL("work", PawGpu, work, false),
    DEFINE_PROP_BOOL("screen", PawGpu, screen, false),
    DEFINE_PROP_STRING("rom", PawGpu, rom),
    DEFINE_PROP_STRING("trace", PawGpu, trace),
    DEFINE_PROP_END_OF_LIST(),
};

static void pawgpu_class_init(ObjectClass *c, void *data)
{
    DeviceClass *d = DEVICE_CLASS(c);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(c);

    k->realize = pawgpu_realize;
    k->config_write = pawgpu_config;
    k->exit = pawgpu_exit;
    k->vendor_id = 0x10de;
    k->device_id = 0x1f91;
    k->revision = 0xa1;
    k->class_id = PCI_CLASS_DISPLAY_3D; /* no screen on it, like the second card in a laptop */
    d->vmsd = &pawgpu_state;
    device_class_set_props(d, pawgpu_properties);
    object_class_property_add_bool(c, "cable", cable_get, cable_set);
    object_class_property_add_bool(c, "nap", nap_get, nap_set);
    set_bit(DEVICE_CATEGORY_MISC, d->categories);
}

static const TypeInfo pawgpu_info = {
    .name = TYPE_PAWGPU, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(PawGpu), .class_init = pawgpu_class_init,
    .interfaces = (InterfaceInfo[]) { { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { } },
};

static void pawgpu_register(void)
{
    type_register_static(&pawgpu_info);
}
type_init(pawgpu_register)
