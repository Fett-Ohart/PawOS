spec2def(guard.cpl guard.spec)

file(GLOB GUARD_PICTURES ${CMAKE_CURRENT_SOURCE_DIR}/resources/*.bin)
add_rc_deps(guard.rc ${CMAKE_CURRENT_SOURCE_DIR}/resources/guard.ico ${GUARD_PICTURES})

add_library(guardcpl MODULE
    card.c
    cloud.c
    draw.c
    send.c
    stick.c
    talk.c
    window.c
    ${REACTOS_SOURCE_DIR}/base/services/pawguard/odd.c
    guard.rc
    ${CMAKE_CURRENT_BINARY_DIR}/guard.def)

# Where drivers are sent in for the free check, such as https://drivers.example.org. Empty: nobody sees that page.
set(PAWOS_REVIEW_HOME "" CACHE STRING "Address of the driver review's server, without a / at its end")
if(PAWOS_REVIEW_HOME MATCHES "^http:")
    message(WARNING "PAWOS_REVIEW_HOME isn't encrypted. That's for tests in a virtual PC only.")
endif()
target_compile_definitions(guardcpl PRIVATE "PAWOS_REVIEW_HOME=L\"${PAWOS_REVIEW_HOME}\"")

set_module_type(guardcpl cpl UNICODE)
set_target_properties(guardcpl PROPERTIES OUTPUT_NAME guard)
add_importlibs(guardcpl comdlg32 setupapi shlwapi user32 gdi32 advapi32 shell32 winhttp ws2_32 version msvcrt kernel32)
add_cd_file(TARGET guardcpl DESTINATION reactos/system32 FOR all)
add_registry_inf(guard_reg.inf)
