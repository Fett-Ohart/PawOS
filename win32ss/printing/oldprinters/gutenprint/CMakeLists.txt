
file(GLOB GUTENPRINT_SOURCE main/*.c)
file(GLOB_RECURSE GUTENPRINT_DATA xml/*.xml)

add_executable(prn_gutenprint ${GUTENPRINT_SOURCE} bundle.c driver.c ../common/pawdrv.c)
target_include_directories(prn_gutenprint PRIVATE include main)
target_compile_definitions(prn_gutenprint PRIVATE HAVE_CONFIG_H strcasecmp=_stricmp strncasecmp=_strnicmp)
set_module_type(prn_gutenprint win32cui)
add_importlibs(prn_gutenprint msvcrt kernel32)

# Gutenprint's own code stays as it is, warnings included
if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    target_compile_options(prn_gutenprint PRIVATE /w)
else()
    target_compile_options(prn_gutenprint PRIVATE -w)
endif()

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gutenprint.dat
    COMMAND ${CMAKE_COMMAND} -DFROM=${CMAKE_CURRENT_SOURCE_DIR}/xml -DTO=${CMAKE_CURRENT_BINARY_DIR}/gutenprint.dat
            -P ${CMAKE_CURRENT_SOURCE_DIR}/bundle.cmake
    DEPENDS ${GUTENPRINT_DATA} bundle.cmake)
add_custom_target(gutenprint_data ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/gutenprint.dat)
add_dependencies(prn_gutenprint gutenprint_data)

add_cd_file(TARGET prn_gutenprint DESTINATION reactos/system32 FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_BINARY_DIR}/gutenprint.dat DESTINATION reactos/system32 FOR all)
