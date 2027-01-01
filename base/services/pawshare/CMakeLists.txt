
list(APPEND SOURCE
    files.c
    secrets.c
    server.c
    service.c
    settings.c
    pawshare.h)

add_executable(pawshare ${SOURCE} pawshare.rc)
target_include_directories(pawshare PRIVATE
    ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/libsmb2/lib
    ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/libsmb2/include
    ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/libsmb2)
target_compile_definitions(pawshare PRIVATE HAVE_CONFIG_H _U_=)
set_module_type(pawshare win32cui UNICODE)
target_link_libraries(pawshare libsmb2)
add_importlibs(pawshare ws2_32 iphlpapi advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET pawshare DESTINATION reactos/system32 FOR all)
add_registry_inf(pawshare_reg.inf)
