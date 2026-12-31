
include_directories(
    ${REACTOS_SOURCE_DIR}/subsystems/win32/csrsrv/include
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/subsys)

add_executable(csrss csrss.c csrss.rc)
set_module_type(csrss nativecui)
target_link_libraries(csrss nt)
add_importlibs(csrss csrsrv ntdll)

# The threads that show error boxes and consoles get this much stack right away.
# It has to work when memory is full, and a stack can't grow then.
if(MSVC)
    target_link_options(csrss PRIVATE "/STACK:0x200000,0x20000")
else()
    target_link_options(csrss PRIVATE "SHELL:-Xlinker --stack -Xlinker 0x200000,0x20000")
endif()

add_dependencies(csrss psdk bugcodes)
add_cd_file(TARGET csrss DESTINATION reactos/system32 FOR all)
if(ARCH STREQUAL "arm64")
    add_cd_file(TARGET csrss DESTINATION ${ARCH}/system32 NO_CAB FOR bootcd regtest)
endif()
