
add_executable(mountiso mountiso.c mountiso.rc)
set_module_type(mountiso win32gui UNICODE)
add_importlibs(mountiso virtdisk shell32 user32 msvcrt kernel32)
add_cd_file(TARGET mountiso DESTINATION reactos/system32 FOR all)
