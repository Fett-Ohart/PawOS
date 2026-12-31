
add_rc_deps(pawemoji.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/emoji.txt
    ${CMAKE_CURRENT_SOURCE_DIR}/lang/paw.rc)
add_executable(pawemoji pawemoji.c pawemoji.rc)
target_link_libraries(pawemoji pawui)
set_module_type(pawemoji win32gui UNICODE)
add_importlibs(pawemoji uxtheme advapi32 gdi32 user32 msvcrt kernel32)
add_cd_file(TARGET pawemoji DESTINATION reactos/system32 FOR all)
