
add_executable(schtasks schtasks.c)
target_link_libraries(schtasks pawtaskc pawtasks)
add_dependencies(schtasks pawtask_client_header)
set_module_type(schtasks win32cui UNICODE)
add_importlibs(schtasks rpcrt4 advapi32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET schtasks DESTINATION reactos/system32 FOR all)
