
add_executable(sethc sethc.c sethc.rc)
set_module_type(sethc win32gui UNICODE)
add_importlibs(sethc user32 shell32 msvcrt kernel32)
add_cd_file(TARGET sethc DESTINATION reactos/system32 FOR all)
