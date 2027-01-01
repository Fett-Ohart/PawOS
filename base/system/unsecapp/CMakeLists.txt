
add_executable(unsecapp unsecapp.c unsecapp.rc)
set_module_type(unsecapp win32gui UNICODE)
target_link_libraries(unsecapp uuid)
add_importlibs(unsecapp ole32 user32 msvcrt kernel32 ntdll)
add_dependencies(unsecapp psdk)
add_cd_file(TARGET unsecapp DESTINATION reactos/system32/wbem FOR all)
