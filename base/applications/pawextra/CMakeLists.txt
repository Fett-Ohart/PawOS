
set(MBEDTLS ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls)

add_executable(pawextra
    main.c
    list.c
    fetch.c
    window.c
    pawextra.rc)

target_link_libraries(pawextra pawupdate_core libarchive pawui uuid)
target_include_directories(pawextra PRIVATE ../pawupdate/core ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs)
target_compile_definitions(pawextra PRIVATE "MBEDTLS_CONFIG_FILE=\"pu_config.h\"")
set_module_type(pawextra win32gui UNICODE)
add_importlibs(pawextra mbedtls bcrypt wininet setupapi advapi32 uxtheme user32 gdi32 shell32 shlwapi ole32 msvcrt kernel32 ntdll)
add_dependencies(pawextra psdk)
add_cd_file(TARGET pawextra DESTINATION reactos/system32 FOR all)
add_registry_inf(pawextra_reg.inf)

set_source_files_properties(pawextra.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/extras.lst;${CMAKE_CURRENT_SOURCE_DIR}/wifi.lst;${CMAKE_CURRENT_SOURCE_DIR}/../pawmedia/programs/cisco-licence.txt;${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h")
