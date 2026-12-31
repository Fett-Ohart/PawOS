
spec2def(joy.cpl joy.spec)
add_rc_deps(joy.rc ${CMAKE_CURRENT_SOURCE_DIR}/resources/applet.ico)

add_library(joy MODULE
    joy.c
    window.c
    joy.rc
    ${CMAKE_CURRENT_BINARY_DIR}/joy.def)

set_module_type(joy cpl UNICODE)
target_link_libraries(joy pawui dinput_data_formats dxguid uuid)
add_importlibs(joy xinput1_3 dinput8 uxtheme gdi32 user32 advapi32 shell32 msvcrt kernel32 ntdll)
add_cd_file(TARGET joy DESTINATION reactos/system32 FOR all)
