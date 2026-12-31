
spec2def(msyuv.dll msyuv.spec)

add_library(msyuv MODULE
    msyuv.c
    msyuv.rc
    ${CMAKE_CURRENT_BINARY_DIR}/msyuv.def)

set_module_type(msyuv win32dll)
target_link_libraries(msyuv pawcamlib)
add_importlibs(msyuv winmm user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET msyuv DESTINATION reactos/system32 FOR all)
