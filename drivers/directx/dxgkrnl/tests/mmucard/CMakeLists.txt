# PROJECT:  PawOS DirectX Graphics Kernel, tests
# LICENSE:  GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:  A pretend card with its own addresses (WDDM 2), on QEMU's "edu" device. Never on a disc.

remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT})
remove_definitions(-DWINVER=${REACTOS_TARGET_NT})
add_definitions(-D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -DNTDDI_VERSION=0x06010000)
remove_definitions(-DDXGKDDI_INTERFACE_VERSION=0x1052)
add_definitions(-DDXGKDDI_INTERFACE_VERSION=0x5023)

add_library(mmucard MODULE EXCLUDE_FROM_ALL mmucard.c)
set_module_type(mmucard kernelmodedriver)
add_importlibs(mmucard dxgkrnl ntoskrnl hal)
