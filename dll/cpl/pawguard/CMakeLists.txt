spec2def(guard.cpl guard.spec)

file(GLOB GUARD_PICTURES ${CMAKE_CURRENT_SOURCE_DIR}/resources/*.bin)
add_rc_deps(guard.rc ${CMAKE_CURRENT_SOURCE_DIR}/resources/guard.ico ${GUARD_PICTURES})

add_library(guardcpl MODULE
    card.c
    cloud.c
    draw.c
    stick.c
    talk.c
    window.c
    ${REACTOS_SOURCE_DIR}/base/services/pawguard/odd.c
    guard.rc
    ${CMAKE_CURRENT_BINARY_DIR}/guard.def)

set_module_type(guardcpl cpl UNICODE)
set_target_properties(guardcpl PROPERTIES OUTPUT_NAME guard)
add_importlibs(guardcpl user32 gdi32 advapi32 shell32 winhttp ws2_32 version msvcrt kernel32)
add_cd_file(TARGET guardcpl DESTINATION reactos/system32 FOR all)
add_registry_inf(guard_reg.inf)
