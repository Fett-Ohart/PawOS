# What RADV needs from the driver graft

RADV is Mesa's Vulkan driver for AMD cards. DXVK and VKD3D-Proton sit on top of it, as on SteamOS. Read in the source of Mesa 26.3.2 and libdrm 2.4.131;
**nothing here has run in PawOS yet**, and the table's order is a reading of the code, not a trace of a real run. The plan agreed with the graft: one device name, `DeviceIoControl` carrying Linux's ioctl numbers and structures unchanged,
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
