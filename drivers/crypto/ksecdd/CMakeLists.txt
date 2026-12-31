
spec2def(ksecdd.sys ksecdd.spec)

include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers/ksecdd)

# The random number generator uses these three files of Mbed TLS as they are
set(MBEDTLS_DIR ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls)
list(APPEND RNG_SOURCE
    ${MBEDTLS_DIR}/aes.c
    ${MBEDTLS_DIR}/ctr_drbg.c
    ${MBEDTLS_DIR}/sha512.c)


list(APPEND SOURCE
    ksecdd.c
    dispatch.c
    crypt.c
    random.c
    rng.c
    ${RNG_SOURCE}
    stubs.c
    ksecdd.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ksecdd.def)

add_library(ksecdd MODULE ${SOURCE})
target_compile_definitions(ksecdd PRIVATE "MBEDTLS_CONFIG_FILE=\"rng_config.h\"")
target_include_directories(ksecdd PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ksecdd cryptlib pseh)
set_module_type(ksecdd kernelmodedriver)
add_importlibs(ksecdd ntoskrnl hal)
add_cd_file(TARGET ksecdd DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_registry_inf(ksecdd_reg.inf)
