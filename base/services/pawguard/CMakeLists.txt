
add_executable(pawguard
    checked.c
    dog.c
    drivers.c
    engines.c
    fresh.c
    known.c
    later.c
    locker.c
    odd.c
    scan.c
    service.c
    signature.c
    # Mbed TLS's SHA-1 and SHA-256, unchanged
    ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls/sha1.c
    ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls/sha256.c
    pawguard.rc)

target_compile_definitions(pawguard PRIVATE "MBEDTLS_CONFIG_FILE=\"sha_config.h\"")
target_include_directories(pawguard PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_module_type(pawguard win32cui UNICODE)
add_importlibs(pawguard advapi32 psapi msvcrt kernel32 ntdll)
add_cd_file(TARGET pawguard DESTINATION reactos/system32 FOR all)
add_registry_inf(pawguard_reg.inf)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/lists/known-drivers.txt DESTINATION reactos/PawGuard FOR all)
add_subdirectory(signer)

# The two engines are programs of their own, built separately (engines/clam/build.sh and engines/yara).
# PAWGUARD_ENGINES names the folder with the built files; without it the disc has no engines.
set(PAWGUARD_ENGINES "" CACHE PATH "Folder with pawclam.exe, pawfresh.exe, pawyara.exe and clamav.crt")
if(PAWGUARD_ENGINES)
    foreach(_file pawclam.exe pawfresh.exe pawyara.exe clamav.crt)
        if(NOT EXISTS ${PAWGUARD_ENGINES}/${_file})
            message(FATAL_ERROR "PAWGUARD_ENGINES is set, but ${PAWGUARD_ENGINES}/${_file} is missing")
        endif()
    endforeach()
    add_cd_file(FILE ${PAWGUARD_ENGINES}/pawclam.exe ${PAWGUARD_ENGINES}/pawfresh.exe
                DESTINATION reactos/PawGuard/Engines/ClamAV FOR all)
    add_cd_file(FILE ${PAWGUARD_ENGINES}/clamav.crt DESTINATION reactos/PawGuard/Engines/ClamAV/certs FOR all)
    add_cd_file(FILE ${PAWGUARD_ENGINES}/pawyara.exe DESTINATION reactos/PawGuard/Engines/YARA-X FOR all)
endif()
