
include_directories(
    ${REACTOS_SOURCE_DIR}/drivers/graft/include/graft
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)

list(APPEND SOURCE
    buttons.c
    gatt.c
    hands.c
    hid.c
    link.c
    main.c
    mgmt.c
    pipe.c
    sdp.c
    sound.c
    store.c)

add_executable(bthserv ${SOURCE} bthserv.rc)
set_module_type(bthserv win32cui)
target_link_libraries(bthserv sbc)
add_importlibs(bthserv advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET bthserv DESTINATION reactos/system32 FOR all)

# The same questions the pairing window asks, by hand: ask state, ask "scan on"
add_executable(btask tests/ask.c)
set_module_type(btask win32cui)
add_importlibs(btask msvcrt kernel32)
