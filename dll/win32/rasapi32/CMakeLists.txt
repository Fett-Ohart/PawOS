
spec2def(rasapi32.dll rasapi32.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    client.c
    errors.c
    other.c
    phonebook.c
    rasapi.c
    ${CMAKE_CURRENT_BINARY_DIR}/rasapi32_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/rasapi32.def)

add_library(rasapi32 MODULE ${SOURCE})
set_module_type(rasapi32 win32dll)
target_link_libraries(rasapi32 wine)
add_delay_importlibs(rasapi32 shell32)
add_importlibs(rasapi32 advapi32 ole32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET rasapi32 DESTINATION reactos/system32 FOR all)
set_wine_module(rasapi32)
