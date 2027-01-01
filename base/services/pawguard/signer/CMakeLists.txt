
set(_mbedtls ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls)

# Only what it needs of Mbed TLS, unchanged, so that this program loads nothing but the system's basics
add_executable(pawsign
    pawsign.c
    sign.c
    ${_mbedtls}/asn1parse.c
    ${_mbedtls}/asn1write.c
    ${_mbedtls}/bignum.c
    ${_mbedtls}/ecdsa.c
    ${_mbedtls}/ecp.c
    ${_mbedtls}/ecp_curves.c
    ${_mbedtls}/md.c
    ${_mbedtls}/md_wrap.c
    ${_mbedtls}/oid.c
    ${_mbedtls}/pk.c
    ${_mbedtls}/pk_wrap.c
    ${_mbedtls}/pkparse.c
    ${_mbedtls}/_reactos_strsafe_wrapper.c
    ${_mbedtls}/platform.c
    ${_mbedtls}/platform_util.c
    ${_mbedtls}/rsa.c
    ${_mbedtls}/rsa_internal.c
    ${_mbedtls}/sha1.c
    ${_mbedtls}/sha256.c
    ${_mbedtls}/sha512.c
    ${_mbedtls}/x509.c
    ${_mbedtls}/x509_crt.c
    pawsign.rc)

target_compile_definitions(pawsign PRIVATE "MBEDTLS_CONFIG_FILE=\"sign_config.h\"")
target_include_directories(pawsign PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_module_type(pawsign win32cui)
add_importlibs(pawsign msvcrt kernel32)
add_cd_file(TARGET pawsign DESTINATION reactos/PawGuard/Engines/Signer FOR all)
