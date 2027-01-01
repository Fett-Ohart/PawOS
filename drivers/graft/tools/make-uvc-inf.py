#!/usr/bin/env python3
"""Writes lxuvc/lxuvc.inf: the cameras that Linux's webcam driver treats specially. All others are pawcam's.

    tools/make-uvc-inf.py LINUX > lxuvc/lxuvc.inf
A webcam has at least two USB interfaces, so NT splits it into functions; the camera is the first one (MI_00), its
microphone stays with the sound driver.
"""
import re, sys
text = open(sys.argv[1] + '/drivers/media/usb/uvc/uvc_driver.c').read()
table = re.search(r'struct usb_device_id uvc_ids\[\] = \{(.*?)\n\};', text, re.S)[1]
cams = {}
for name, v, p in re.findall(r'/\*\s*([^*]*?)\s*\*/\s*\{[^}]*?\.idVendor\s*=\s*0x(\w+),\s*\.idProduct\s*=\s*0x(\w+)', table):
    cams[int(v, 16), int(p, 16)] = re.sub(r'[^\w .()/+-]', ' ', name.split('\n')[0]).strip()
if len(cams) < 50: sys.exit('the table looks different now')
print('''; LXUVC.INF
; PawOS driver graft: webcams with habits of their own, run by Linux's uvcvideo.
; Made by tools/make-uvc-inf.py from the driver's own table: drivers/media/usb/uvc/uvc_driver.c

[Version]
Signature  = "$Windows NT$"
LayoutFile = layout.inf
Class      = Camera
ClassGUID  = {ca3e7ab9-b4c3-4ae6-8251-579ef933890f}
Provider   = %PawOS%
DriverVer  = 12/31/2026,1.00.0.0

[DestinationDirs]
DefaultDestDir = 12

[ClassInstall32]
AddReg = CameraClass.AddReg

[CameraClass.AddReg]
HKR, , , 0, %ClassName%
HKR, , Icon, 0, "-60"

[Manufacturer]
%PawOS% = Cameras

[Cameras]''')
for (v, p), name in sorted(cams.items()): print(f'"{name}" = Lxuvc_Inst, USB\\VID_{v:04X}&PID_{p:04X}&MI_00')
print('''
[Lxuvc_Inst.NT]
CopyFiles = Lxuvc_CopyFiles

[Lxuvc_CopyFiles]
lxuvc.sys

[Lxuvc_Inst.NT.Services]
AddService = lxuvc, 0x00000002, Lxuvc_Service_Inst

[Lxuvc_Service_Inst]
ServiceType   = 1
StartType     = 3
ErrorControl  = 1
ServiceBinary = %12%\\lxuvc.sys

[Strings]
PawOS     = "PawOS"
ClassName = "Cameras"''')
