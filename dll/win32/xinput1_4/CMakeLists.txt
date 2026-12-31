
spec2def(xinput1_4.dll xinput1_4.spec)

list(APPEND SOURCE
    xinput1_4_main.c
    ${CMAKE_CURRENT_BINARY_DIR}/xinput1_4.def)

add_library(xinput1_4 MODULE ${SOURCE} version.rc)
set_module_type(xinput1_4 win32dll)
add_importlibs(xinput1_4 xinput1_3 msvcrt kernel32)
add_cd_file(TARGET xinput1_4 DESTINATION reactos/system32 FOR all)
set_wine_module(xinput1_4)
