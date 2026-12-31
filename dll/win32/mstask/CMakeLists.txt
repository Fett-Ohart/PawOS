
include_directories(BEFORE
    ${REACTOS_BINARY_DIR}/dll/win32/netapi32)
generate_idl_iids(mstask_local.idl)
spec2def(mstask.dll mstask.spec)

add_library(mstask MODULE
    mstask.cpp
    stubs.c
    precomp.h
    rsrc.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mstask_local_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/mstask_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/mstask.def)

set_module_type(mstask win32dll UNICODE)
target_link_libraries(mstask pawtaskc pawtasks uuid wine)
add_importlibs(mstask ole32 shell32 user32 advapi32 rpcrt4 msvcrt kernel32 ntdll)
add_dependencies(mstask netapi32 pawtask_client_header)
add_cd_file(TARGET mstask DESTINATION reactos/system32 FOR all)
