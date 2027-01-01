
# A pretend Wi-Fi card for the WDI part of ndis.sys. Not on the disc: build it
# with "ninja wdicard", put wdicard.sys into system32\drivers and wdicard.inf
# into inf, and start QEMU with "-device edu".
add_definitions(
    -DNDIS620_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNTDDI_VERSION=0x06010000)

include_directories(${REACTOS_SOURCE_DIR}/sdk/lib/drivers/rsna_supplicant)

add_library(wdicard MODULE EXCLUDE_FROM_ALL wdicard.c)
set_module_type(wdicard kernelmodedriver)
target_link_libraries(wdicard rsna_supplicant)
add_importlibs(wdicard ndis ntoskrnl hal)
