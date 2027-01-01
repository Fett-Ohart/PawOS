
add_executable(pawkeep pawkeep.c signin.c pawkeep.rc)
target_link_libraries(pawkeep pawui uuid)
set_module_type(pawkeep win32gui UNICODE)
add_importlibs(pawkeep uxtheme shell32 advapi32 gdi32 user32 msvcrt kernel32)
add_dependencies(pawkeep psdk)
add_cd_file(TARGET pawkeep DESTINATION reactos/system32 FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/getclaude.cmd DESTINATION reactos/system32 FOR all)
