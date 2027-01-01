
add_executable(pawvpn
    cert.c
    ikev2.c
    ikelink.c
    ikesystem.c
    mschap.c
    secret.c
    service.c
    sstp.c
    sstplink.c
    tun.c
    wg.c
    wgconf.c
    wgcrypto.c
    wgsystem.c
    wireguard.c
    x25519.c
    pawvpn.rc)

target_link_libraries(pawvpn symcrypt uuid)
set_module_type(pawvpn win32cui UNICODE)
add_importlibs(pawvpn advapi32 crypt32 dnsapi iphlpapi nci ole32 secur32 setupapi user32 ws2_32 msvcrt kernel32 ntdll)
add_cd_file(TARGET pawvpn DESTINATION reactos/system32 FOR all)
add_registry_inf(pawvpn_reg.inf)
