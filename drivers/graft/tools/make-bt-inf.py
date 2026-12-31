#!/usr/bin/env python3
"""Writes btusb/lxbtusb.inf: which adapters it is for comes from Linux's own table.

    tools/make-bt-inf.py LINUX > btusb/lxbtusb.inf
"""
import re, sys

text = re.sub(r'/\*.*?\*/', '', open(sys.argv[1] + '/drivers/bluetooth/btusb_main.c').read(), flags=re.S)
kinds = {}
for table in re.findall(r'struct usb_device_id (?:btusb|quirks)_table\[\] = \{(.*?)\n\};', text, re.S):
    for vendor, device, info in re.findall(r'\{\s*USB_DEVICE\(\s*0x(\w+)\s*,\s*0x(\w+)\s*\)\s*(?:,\s*\.driver_info\s*=\s*([^}]*))?\}', table):
        kinds[(vendor.upper().zfill(4), device.upper().zfill(4))] = info
ids = sorted(k for k, info in kinds.items() if 'BTUSB_IGNORE' not in info)
if len(ids) < 300: sys.exit('the table looks different now')
print('''\
;
; PawOS driver graft: Bluetooth adapters on USB, run by Linux's own driver (btusb).
; Made by tools/make-bt-inf.py from the driver's own table: drivers/bluetooth/btusb_main.c
;

[Version]
Signature  = "$Windows NT$"
LayoutFile = layout.inf
Class      = Bluetooth
ClassGUID  = {e0cbf06c-cd8b-4647-bb8a-263b43f0f974}
Provider   = %PawOS%
DriverVer  = 12/31/2026,1.00

[DestinationDirs]
DefaultDestDir = 12
BluetoothClass_CopyFiles = 11

[ClassInstall32.NT]
AddReg    = BluetoothClass_AddReg
CopyFiles = BluetoothClass_CopyFiles

[BluetoothClass_AddReg]
HKR, , , 0, %ClassName%
HKR, , NoInstallClass, 0, 1
HKR, , Installer32, , "bthci.dll,BluetoothClassInstaller"
HKR, , Icon, 0, "201"

[BluetoothClass_CopyFiles]
bthci.dll

[Manufacturer]
%PawOS% = Adapters

[Adapters]
; the whole adapter, also when it is a gadget with several parts
%Adapter% = LXBTUSB_Inst, USB\\Class_E0&SubClass_01&Prot_01
%Adapter% = LXBTUSB_Inst, USB\\DevClass_E0&SubClass_01&Prot_01
; those that don't say what they are, and those that need something special''')
for v, d in ids: print(f'%Adapter% = LXBTUSB_Inst, USB\\VID_{v}&PID_{d}')
print('''
[LXBTUSB_Inst.NT]
CopyFiles = LXBTUSB_CopyFiles

[LXBTUSB_CopyFiles]
lxbtusb.sys

[LXBTUSB_Inst.NT.Services]
AddService = lxbtusb, 0x00000002, LXBTUSB_Service_Inst

[LXBTUSB_Service_Inst]
ServiceType   = 1
StartType     = 3
ErrorControl  = 0
ServiceBinary = %12%\\lxbtusb.sys
LoadOrderGroup = Base

[Strings]
PawOS = "PawOS"
Adapter = "Bluetooth adapter (Linux driver graft)"
ClassName = "Bluetooth"''')
