#!/usr/bin/env python3
"""Writes the .inf file of a network driver: which cards or USB gadgets it is for comes from the driver's own table.

The maker's own driver must win over ours whenever somebody puts it in. So the cards are named only as "compatible"
(the empty place between the commas) and the date is an old one: setupapi takes the better match first, then the newer date.

    tools/make-inf.py LINUX NAME "Name people see" FILE...  >  net/netNAME.inf
FILE: the Linux files with the table and with the numbers it uses, below LINUX.
"""
import re, sys

linux, name, title, *files = sys.argv[1:]
text = ''.join(open(f'{linux}/{f}').read() for f in ['include/linux/pci_ids.h', 'include/linux/usb/r8152.h'] + files)
text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
numbers = dict(re.findall(r'#define\s+(\w+)\s+\(?(0x[0-9A-Fa-f]+|\d+)\b', text))
number = lambda w: int(w) if w.isdigit() else int(w if w.startswith("0x") else numbers[w], 0)
cards = []
for table in re.findall(r'struct pci_device_id \w+\[\](?: \w+)? = \{(.*?)\n\};', text, re.S):
    for vdevice, vendor, device in re.findall(r'\bPCI_(V?)DEVICE(?:_DATA)?\(\s*(\w+)\s*,\s*(\w+)', table):
        cards.append((number(('PCI_VENDOR_ID_' if vdevice else '') + vendor), number(device)))
    for device in re.findall(r'BRCMF_PCIE_DEVICE\((\w+)', table): cards.append((0x14E4, number(device)))
    for device in re.findall(r'IWL_PCI_DEVICE\((\w+)', table): cards.append((0x8086, number(device)))
    for vendor, device in re.findall(r'PCI_DEVICE_SUB\(\s*(\w+)\s*,\s*(\w+)', table): cards.append((number(vendor), number(device)))
if name == 'lxbrcmsmac': cards = [c for c in cards if c[1] in (0x0576, 0x4313, 0x4353, 0x4357, 0x4727, 43224)]  # the bus driver knows more chips than the Wi-Fi driver (brcms_c_chipmatch_pci)
cards = [f'PCI\\VEN_{v:04X}&DEV_{d:04X}' for v, d in sorted(set(cards))]
usb = set()
for table in re.findall(r'struct usb_device_id \w+\[\](?: \w+)? = \{(.*?)\n\};', text, re.S):
    table = re.sub(r'^#ifdef CONFIG_\w+_UNKNOWN.*?^#endif', '', table, flags=re.S | re.M)
    for vendor, device in re.findall(r'\bUSB_(?:DEVICE|DEVICE_INTERFACE_\w+|DEVICE_AND_INTERFACE_INFO)\(\s*(\w+)\s*,\s*(\w+)', table): usb.add((number(vendor), number(device)))
    for maker, device in re.findall(r'\b(BRCMF|LINKSYS|CYPRESS)_USB_DEVICE\((\w+)', table): usb.add((number({'BRCMF': 'BRCM_USB_VENDOR_ID_BROADCOM', 'LINKSYS': 'BRCM_USB_VENDOR_ID_LINKSYS', 'CYPRESS': 'CY_USB_VENDOR_ID_CYPRESS'}[maker]), number(device)))
cards += [f'USB\\VID_{v:04X}&PID_{d:04X}' for v, d in sorted(usb)]
if name == 'lxusbnet': cards += ['USB\\Class_02&SubClass_06', 'USB\\Class_02&SubClass_0D']  # any adapter that follows the common rules: CDC ECM and NCM
if not cards: sys.exit('no cards found')
u = name.upper()
bus = '\nBusType = 5 ; PCIBus' if cards[0].startswith('PCI') else '\nBusType = 15 ; PNPBus'
print(f''';
; PawOS driver graft: {title}, run by Linux's own driver.
; Made by tools/make-inf.py from the driver's own table: {files[-1]}
;

[Version]
Signature  = "$Windows NT$"
LayoutFile = layout.inf
Class      = Net
ClassGUID  = {{4D36E972-E325-11CE-BFC1-08002BE10318}}
Provider   = %PawOS%
DriverVer  = 01/01/2001,1.00
PawOS      = 1

[DestinationDirs]
DefaultDestDir = 12

[Manufacturer]
%PawOS% = Cards

[Cards]''')
for c in cards: print(f'%Card% = {u}_Inst.ndi,,{c}')
print(f'''
[{u}_Inst.ndi.NT]
Characteristics = 0x4 ; NCF_PHYSICAL{bus}
AddReg = {u}_AddReg.NT
CopyFiles = {u}_CopyFiles.NT

[{u}_CopyFiles.NT]
{name}.sys

[{u}_AddReg.NT]
HKR, Ndi,            Service,    0, "{name}"
HKR, Ndi\\Interfaces, UpperRange, 0, "ndis5"
HKR, Ndi\\Interfaces, LowerRange, 0, "ethernet"

[{u}_Inst.ndi.NT.Services]
AddService = {name}, 0x00000002, {u}_Service_Inst

[{u}_Service_Inst]
ServiceType   = 1
StartType     = 3
ErrorControl  = 0
ServiceBinary = %12%\\{name}.sys
LoadOrderGroup = NDIS

[Strings]
PawOS = "PawOS"
Card = "{title}"''')
