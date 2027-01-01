// SPDX-License-Identifier: GPL-2.0-only
/*
 * ACPI is off for the Linux side: PawOS runs the PC's own ACPI code, and two masters would fight. What a driver
 * needs from it is handed over in another way Linux already has. So far that is one thing, the video BIOS:
 * AMD's chips have a table for it, a laptop's NVIDIA chip has a method _ROM below its ACPI name.
 */
#include <linux/pci.h>
#include <linux/slab.h>
#include <graft/host.h>

/* Table VFCT: the video BIOSes of a PC's AMD chips, each with the place of its chip in front */
struct vfct { u8 head[36], uuid[16]; __le32 first; u8 rest[20]; } __packed;
struct vfct_image { __le32 bus, slot, func; __le16 vendor, device, subvendor, subdevice; __le32 revision, length; u8 bios[]; } __packed;

/*
 * A chip inside a processor has no memory chip of its own for its BIOS, so the PC's BIOS leaves a copy in this table.
 * On other kinds of computers Linux writes the place of such a copy into pci_dev.rom, and drivers look there too.
 */
static void rom_from_table(struct pci_dev *d)
{
	h_u64 phys;
	h_u32 size, at;
	struct vfct *t = host_acpi_table("VFCT", &phys, &size);

	if (!t) return;
	for (at = size < sizeof(*t) ? size : le32_to_cpu(t->first); at < size && size - at > sizeof(struct vfct_image);) {
		struct vfct_image *i = (void *)t + at;
		u32 n = le32_to_cpu(i->length);
		at += sizeof(*i);
		if (n > size - at) break;
		if (n && le16_to_cpu(i->vendor) == d->vendor && le16_to_cpu(i->device) == d->device && le32_to_cpu(i->bus) == d->bus->number &&
		    le32_to_cpu(i->slot) == PCI_SLOT(d->devfn) && le32_to_cpu(i->func) == PCI_FUNC(d->devfn)) {
			d->rom = phys + at;
			d->romlen = n;
			dev_info(&d->dev, "video BIOS found in the PC's table VFCT, %u bytes\n", n);
			break;
		}
		at += n;
	}
	if (!d->rom) dev_info(&d->dev, "the PC has a table VFCT, but no video BIOS for this chip in it\n");
	host_free(t);
}

void graft_rom_owner(struct pci_dev *d, void *rom); /* it goes when the card goes */

void graft_rom_from_firmware(struct pci_dev *d)
{
	h_u64 phys;
	h_u32 size;
	void *rom;

	rom_from_table(d);
	if (d->rom || d->vendor != PCI_VENDOR_ID_NVIDIA) return;
	rom = host_acpi_rom(d->bus->number, d->devfn, d->vendor, &phys, &size);
	if (!rom) return;
	d->rom = phys;
	d->romlen = size;
	dev_info(&d->dev, "video BIOS from the PC's own BIOS (_ROM), %u bytes\n", size);
	graft_rom_owner(d, rom);
}
