
add_rc_deps(displayswitch.rc ${CMAKE_CURRENT_SOURCE_DIR}/displayswitch.ico)
add_executable(displayswitch displayswitch.c displayswitch.rc)
set_module_type(displayswitch win32gui UNICODE)
target_link_libraries(displayswitch pawui)
add_importlibs(displayswitch uxtheme advapi32 gdi32 user32 msvcrt kernel32)
add_cd_file(TARGET displayswitch DESTINATION reactos/system32 FOR all)
