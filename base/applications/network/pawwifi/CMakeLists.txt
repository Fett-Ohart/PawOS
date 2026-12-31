
add_executable(pawwifi pawwifi.c pawwifi.rc)
target_link_libraries(pawwifi pawui)
set_module_type(pawwifi win32gui UNICODE)
add_importlibs(pawwifi uxtheme gdi32 user32 msvcrt kernel32)
add_cd_file(TARGET pawwifi DESTINATION reactos/system32 FOR all)
