
spec2def(ntprint.dll ntprint.spec)

list(APPEND SOURCE
    ntprint.c
    ${CMAKE_CURRENT_BINARY_DIR}/ntprint_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/ntprint.def)

add_library(ntprint MODULE ${SOURCE} ntprint.rc)
set_module_type(ntprint win32dll)
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos)
target_link_libraries(ntprint wine)
add_importlibs(ntprint winspool setupapi user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET ntprint DESTINATION reactos/system32 FOR all)
set_wine_module(ntprint)
