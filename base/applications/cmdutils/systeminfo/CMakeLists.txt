
add_executable(systeminfo systeminfo.c systeminfo.rc)
set_module_type(systeminfo win32cui UNICODE)
target_link_libraries(systeminfo conutils)
add_importlibs(systeminfo iphlpapi ws2_32 advapi32 user32 msvcrt kernel32)
add_cd_file(TARGET systeminfo DESTINATION reactos/system32 FOR all)
