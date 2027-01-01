
set(BTRFS ${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)
set(MBEDTLS ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls)

# What came from the internet gets read and checked in here. It knows nothing of PawOS, tests/run.sh tests it anywhere.
file(GLOB PU_ZSTD ${BTRFS}/zstd/*.c)
add_library(pawupdate_core STATIC
    core/note.c
    core/pack.c
    ${PU_ZSTD}
    ${BTRFS}/xxhash.c
    ${MBEDTLS}/asn1parse.c
    ${MBEDTLS}/asn1write.c
    ${MBEDTLS}/bignum.c
    ${MBEDTLS}/ecdsa.c
    ${MBEDTLS}/ecp.c
    ${MBEDTLS}/ecp_curves.c
    ${MBEDTLS}/platform.c
    ${MBEDTLS}/platform_util.c
    ${MBEDTLS}/sha256.c)
target_include_directories(pawupdate_core BEFORE PRIVATE ../pawbackup/core/zstd_user core ${BTRFS} ${BTRFS}/zstd
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs)
target_compile_definitions(pawupdate_core PRIVATE "MBEDTLS_CONFIG_FILE=\"pu_config.h\"")
if(NOT MSVC)
    target_compile_options(pawupdate_core PRIVATE -O2 -Wno-unused-function -Wno-unused-but-set-variable -Wno-unused-variable)
endif()
add_dependencies(pawupdate_core psdk)

add_executable(pawupdate
    main.cpp
    net.c
    service.c
    step.c
    window.cpp
    ../pawbackup/tracks.c
    ../pawkit/canvas.cpp
    pawupdate.rc)
target_include_directories(pawupdate PRIVATE ../pawkit)

# A key for tests: 128 hex digits, from "make_update.py show KEY.pem". Never for a PawOS that others get.
set(PAWOS_UPDATE_TEST_KEY "" CACHE STRING "Public key of test updates, 128 hex digits")
if(PAWOS_UPDATE_TEST_KEY)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _key "${PAWOS_UPDATE_TEST_KEY}")
    target_compile_definitions(pawupdate PRIVATE "PAWOS_UPDATE_TEST_KEY=${_key}")
    message(WARNING "This PawOS believes updates that are signed with a test key")
endif()

target_link_libraries(pawupdate pawupdate_core pawui uuid cpprt)
set_module_type(pawupdate win32gui UNICODE)
add_importlibs(pawupdate wininet setupapi advapi32 uxtheme user32 gdi32 shell32 shlwapi comctl32 ole32 msvcrt kernel32 ntdll)
add_dependencies(pawupdate psdk)
add_cd_file(TARGET pawupdate DESTINATION reactos/system32 FOR all)
add_registry_inf(pawupdate_reg.inf)

set_source_files_properties(pawupdate.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h")
