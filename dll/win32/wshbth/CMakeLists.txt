
spec2def(wshbth.dll wshbth.spec)

include_directories(${REACTOS_SOURCE_DIR}/drivers/graft/include)

list(APPEND SOURCE
    wshbth.c
    wshbth.rc
    ${CMAKE_CURRENT_BINARY_DIR}/wshbth.def)

add_library(wshbth MODULE ${SOURCE})
set_module_type(wshbth win32dll UNICODE)
add_delay_importlibs(wshbth bluetoothapis)
add_importlibs(wshbth ws2_32 msvcrt kernel32)
add_cd_file(TARGET wshbth DESTINATION reactos/system32 FOR all)
