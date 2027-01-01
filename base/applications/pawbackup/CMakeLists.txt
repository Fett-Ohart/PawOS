
set(BTRFS ${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)
set(MBEDTLS ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls)

# The backup itself. It knows nothing of PawOS, tests/run.sh tests it on any computer.
file(GLOB PB_ZSTD ${BTRFS}/zstd/*.c)
add_library(pawbackup_core STATIC
    core/crypt.c
    core/list.c
    core/repo.c
    ${PB_ZSTD}
    ${BTRFS}/xxhash.c
    ${MBEDTLS}/aes.c
    ${MBEDTLS}/aesni.c
    ${MBEDTLS}/cipher.c
    ${MBEDTLS}/cipher_wrap.c
    ${MBEDTLS}/gcm.c
    ${MBEDTLS}/platform_util.c
    ${MBEDTLS}/sha256.c)
target_include_directories(pawbackup_core BEFORE PRIVATE core/zstd_user core ${BTRFS} ${BTRFS}/zstd
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs)
target_compile_definitions(pawbackup_core PRIVATE "MBEDTLS_CONFIG_FILE=\"crypt_config.h\"")
if(NOT MSVC)
    target_compile_options(pawbackup_core PRIVATE -O2 -Wno-unused-function -Wno-unused-but-set-variable -Wno-unused-variable)
    if(ARCH STREQUAL "amd64")
        target_compile_options(pawbackup_core PRIVATE -maes -mpclmul)
    endif()
endif()
add_dependencies(pawbackup_core psdk)

add_executable(pawbackup
    main.cpp
    os_win.c
    plan.c
    putback.c
    save.c
    tracks.c
    window.cpp
    ../pawkit/canvas.cpp
    pawbackup.rc)
target_include_directories(pawbackup PRIVATE ../pawkit)
target_link_libraries(pawbackup pawbackup_core pawui uuid cpprt)
set_module_type(pawbackup win32gui UNICODE)
add_importlibs(pawbackup advapi32 uxtheme user32 gdi32 shell32 shlwapi comctl32 ole32 msvcrt kernel32 ntdll)
add_dependencies(pawbackup psdk)
add_cd_file(TARGET pawbackup DESTINATION reactos/system32 FOR all)
add_registry_inf(pawbackup_reg.inf)

set_source_files_properties(pawbackup.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h;${CMAKE_CURRENT_SOURCE_DIR}/backup.ico")
