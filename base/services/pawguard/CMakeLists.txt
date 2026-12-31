
add_executable(pawguard
    dog.c
    engines.c
    fresh.c
    locker.c
    odd.c
    scan.c
    service.c
    # Mbed TLS's SHA-256, unchanged
    ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls/sha256.c
    pawguard.rc)

target_compile_definitions(pawguard PRIVATE "MBEDTLS_CONFIG_FILE=\"sha_config.h\"")
target_include_directories(pawguard PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_module_type(pawguard win32cui UNICODE)
add_importlibs(pawguard advapi32 psapi msvcrt kernel32 ntdll)
add_cd_file(TARGET pawguard DESTINATION reactos/system32 FOR all)
add_registry_inf(pawguard_reg.inf)
