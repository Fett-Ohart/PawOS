# What RADV needs from the driver graft

RADV is Mesa's Vulkan driver for AMD cards. DXVK and VKD3D-Proton sit on top of it, as on SteamOS. Read in the source of Mesa 26.3.2 and libdrm 2.4.131;
since then RADV has run in PawOS with pretend chips that answer but don't draw (last section), never with a real card. The plan agreed with the graft: one device name, `DeviceIoControl` carrying Linux's ioctl numbers and structures unchanged,
and one extra call that maps memory. On our side comes a small stand-in for libdrm and a RADV that is changed as little as possible.

## 1. Finding the card

- A list of cards with their PCI ids and place on the bus (`drmGetDevices2` in `vk_instance.c`, `drmGetDevice2`)
- `DRM_IOCTL_VERSION` must answer with the name `amdgpu` (`drmGetVersion`, `radv_physical_device.c`)
- `DRM_IOCTL_GET_CAP`: read once, for `ADDFB2_MODIFIERS`; 0 is a fine answer. Timelines are found out by trying a wait
- `AMDGPU_INFO`, in this order of need: `ACCEL_WORKING`, `DEV_INFO`, `MEMORY`, `HW_IP_INFO`, `HW_IP_COUNT`, `FW_VERSION` (graphics, compute), `READ_MMR_REG`,
  `MAX_IBS`. Later: `VRAM_USAGE`, `VIS_VRAM_USAGE`, `GTT_USAGE`, `SENSOR`, `TIMESTAMP`, `VIDEO_CAPS`, `GPUVM_FAULT`, `UQ_FW_AREAS`

## 2. The first triangle

| Call | What for |
|---|---|
| `AMDGPU_GEM_CREATE`, `GEM_CLOSE` | get and give back memory for the card |
| `AMDGPU_GEM_MMAP` + the extra mapping call | see that memory from the program. Needs write-combining (or uncached) for the card's own memory |
| `AMDGPU_GEM_VA` | give memory an address on the card. `libdrm` itself hands out the numbers |
| `AMDGPU_VM` | reserve a VMID, only when asked for |
| `AMDGPU_CTX` | make and free a context, ask whether the card was reset |
| `AMDGPU_CS` | send work, with the chunks `IB`, `FENCE`, `SYNCOBJ_IN/OUT`, `SYNCOBJ_TIMELINE_WAIT/SIGNAL`, `BO_HANDLES` |
| `AMDGPU_WAIT_CS` | wait for that work |
| `SYNCOBJ_CREATE`, `DESTROY`, `WAIT`, `RESET`, `SIGNAL`, `TIMELINE_WAIT`, `TIMELINE_SIGNAL`, `QUERY`, `TRANSFER` | fences and semaphores between processor and card |

A first picture can skip the card's screen part: draw, copy the finished picture into ordinary memory, and let GDI put it into the window. That is what the software driver does too.

## 3. For real games

- `AMDGPU_GEM_USERPTR`, `GEM_METADATA`, `GEM_OP`, `GEM_WAIT_IDLE`
- `PRIME_HANDLE_TO_FD` / `FD_TO_HANDLE` and the same pair for syncobj: sharing between programs. On NT a real handle has to stand in for Linux's file number
- Showing pictures without copying them through GDI, with vsync
- `AMDGPU_USERQ*`: not needed, the old way of sending work stays

## 4. What has to change in Mesa

RADV already compiles for Windows, but only as a shader compiler: the card side is cut out.

- `src/amd/common/ac_linux_drm.h`: on Windows every call is an empty shell
- `src/amd/vulkan/radv_physical_device.c`: `radv_physical_device_try_create` gives up on Windows
- `src/amd/vulkan/radv_device.c`: parts left out under `_WIN32`
- `src/amd/vulkan/meson.build`: the `winsys/amdgpu` files are only built where libdrm is

The changes would sit behind a new build option, so that they could be offered to Mesa.

## Which card, which game version

The graft proposes the Vega 8 (GFX9) first and an RX 6800 class card after it. RADV supports both. Aim for DirectX 11 first: it asks less of the driver than DirectX 12.

## An RX 6800 (Navi 21, GFX10.3)

Tried on December 31, 2026 in QEMU: `PAWDRM_CHIP=navi21` with the pretend chip in `pawdrm/`. RADV names it "RADV NAVI21"; the Vulkan cube and the DirectX 11 cube start, run (74 and 27 pictures)
and close, with black windows. It asks for the same calls as the Vega 8, no new ones. So our side is ready to try; what a real card needs comes from the driver under it:

- **Firmware:** the twelve files `sienna_cichlid_*.bin` of linux-firmware (`ce dmcub me mec mec2 pfp rlc sdma smc sos ta vcn`). The package for the Vega 8 only holds `raven`, `raven2` and `picasso`.
- **Start:** the card finds out about its own parts from a table in its memory, and needs its security processor (PSP 11) and its power manager (SMU 11) before it draws. None of that has run in PawOS.
- **Memory:** 16 GB of its own. How much of it the processor can see at once depends on the PC's setup ("Resizable BAR"); 256 MB has to be enough.
- **Limits before heavy work:** let the driver set a lower power limit and switch GFXOFF off (`amdgpu` has a setting for each), because some cards of this class crash under sudden load.
- **Screen:** not needed at first. Our pictures are copied into the window through GDI. A game needs AMD's own screen part (DCN 3.0) later, for speed and for steady frames.

Not checked: DirectX 12 with the pretend Navi 21, and anything heavier than a cube. A pretend chip can't show whether a picture would be right.
