
spec2def(sechost.dll sechost.spec)

list(APPEND SOURCE
    sechost.rc
    ${CMAKE_CURRENT_BINARY_DIR}/sechost.def)

# Only passes the calls on, so it has no code of its own
add_library(sechost MODULE ${SOURCE})
set_target_properties(sechost PROPERTIES LINKER_LANGUAGE "C")
set_module_type(sechost win32dll ENTRYPOINT 0)
add_importlibs(sechost advapi32 kernel32 ntdll)
add_cd_file(TARGET sechost DESTINATION reactos/system32 FOR all)
