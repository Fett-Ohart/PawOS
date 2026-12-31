
spec2def(ntshrui.dll ntshrui.spec)

list(APPEND SOURCE
    ntshrui.cpp
    ${REACTOS_SOURCE_DIR}/base/services/pawshare/settings.c)

add_library(ntshrui MODULE
    ${SOURCE}
    ntshrui.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ntshrui.def)

set_module_type(ntshrui win32dll UNICODE)
target_link_libraries(ntshrui uuid cpprt atl_classes)
add_importlibs(ntshrui iphlpapi ws2_32 shlwapi comctl32 ole32 oleaut32 shell32 gdi32 user32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET ntshrui DESTINATION reactos/system32 FOR all)
