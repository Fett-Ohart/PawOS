
add_library(pawui pawui.c userpic.c)
add_dependencies(pawui psdk)

# A window to copy from, not on the CD: ninja pawui_example
add_executable(pawui_example EXCLUDE_FROM_ALL example.c)
target_link_libraries(pawui_example pawui)
set_module_type(pawui_example win32gui UNICODE)
add_importlibs(pawui_example uxtheme gdi32 user32 msvcrt kernel32)
