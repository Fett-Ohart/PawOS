
spec2def(ippmon.dll ippmon.spec)

list(APPEND SOURCE
    caps.c
    discover.c
    http.c
    ipp.c
    job.c
    mdns.c
    old.c
    port.c
    raster.c
    usb.c
    precomp.h)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos)

add_library(ippmon MODULE
    ${SOURCE}
    ippmon.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ippmon.def)

set_module_type(ippmon win32dll UNICODE)
target_link_libraries(ippmon wine)
add_importlibs(ippmon advapi32 spoolss user32 ws2_32 iphlpapi msvcrt kernel32 ntdll)
add_delay_importlibs(ippmon winhttp setupapi)
target_link_libraries(ippmon delayimp)
add_pch(ippmon precomp.h SOURCE)
add_cd_file(TARGET ippmon DESTINATION reactos/system32 FOR all)
