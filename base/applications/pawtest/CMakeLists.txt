
add_executable(pawtest main.c hide.c parts.c sound.c system.c pawtest.h pawtest.rc)
target_link_libraries(pawtest pawui uuid)
set_module_type(pawtest win32gui UNICODE)
# hid and psapi only when a check needs them, so the window opens even where one is missing
add_delay_importlibs(pawtest hid psapi winmm iphlpapi ws2_32)
add_importlibs(pawtest setupapi cfgmgr32 ole32 uxtheme shell32 advapi32 gdi32 user32 msvcrt kernel32 ntdll)
add_dependencies(pawtest psdk)
add_cd_file(TARGET pawtest DESTINATION reactos/system32 FOR all)
