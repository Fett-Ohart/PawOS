
spec2def(cryptbase.dll cryptbase.spec)

list(APPEND SOURCE
    cryptbase.rc
    ${CMAKE_CURRENT_BINARY_DIR}/cryptbase.def)

# Only passes the calls on, so it has no code of its own
add_library(cryptbase MODULE ${SOURCE})
set_target_properties(cryptbase PROPERTIES LINKER_LANGUAGE "C")
set_module_type(cryptbase win32dll ENTRYPOINT 0)
add_importlibs(cryptbase advapi32 kernel32 ntdll)
add_cd_file(TARGET cryptbase DESTINATION reactos/system32 FOR all)
