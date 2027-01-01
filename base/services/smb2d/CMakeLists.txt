
list(APPEND SOURCE
    logins.c
    netfind.c
    pipe.c
    service.c
    smbfs.c
    work.c
    smb2d.h)

add_executable(smb2d ${SOURCE} smb2d.rc)
target_include_directories(smb2d PRIVATE
    ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/libsmb2/reactos)
set_module_type(smb2d win32cui UNICODE)
target_link_libraries(smb2d libsmb2)
add_importlibs(smb2d ws2_32 iphlpapi secur32 user32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET smb2d DESTINATION reactos/system32 FOR all)
add_registry_inf(smb2d_reg.inf)
