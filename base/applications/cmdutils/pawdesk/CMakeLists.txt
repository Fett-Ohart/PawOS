
add_executable(pawdesk pawdesk.c pawdesk.rc)
set_module_type(pawdesk win32cui UNICODE)
target_link_libraries(pawdesk conutils)
add_importlibs(pawdesk gdiplus gdi32 user32 msvcrt kernel32)
add_cd_file(TARGET pawdesk DESTINATION reactos/system32 FOR all)
