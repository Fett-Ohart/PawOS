#
# Wintun 0.14.1: a virtual network card whose cable ends in a program.
# The VPN service (base/services/pawvpn) puts its packets through it, and so do
# WireGuard, OpenVPN, Tailscale and others with their own copy of wintun.dll.
# See README.md for where it comes from and what was changed.
#

add_definitions(
    -DNDIS_MINIPORT_DRIVER=1
    -DNDIS620_MINIPORT=1
    -DNDIS683_MINIPORT=1
    -DNDIS_WDM=1
    -DNDIS_LEGACY_DRIVER=1
    -DNDIS_LEGACY_MINIPORT=1
    -DWINTUN_VERSION_MAJ=0
    -DWINTUN_VERSION_MIN=14
    -DWINTUN_VERSION_REL=1)

add_library(wintun MODULE wintun.c wintun.rc)
set_module_type(wintun kernelmodedriver)
target_link_libraries(wintun ${PSEH_LIB})
add_importlibs(wintun ndis ntoskrnl hal)
add_cd_file(TARGET wintun DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(wintun netwintun.inf)
