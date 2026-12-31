
add_definitions(-D__WINESRC__)
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/wine)

spec2def(windows.ui.dll windows.ui.spec)

add_library(windows.ui MODULE
    uisettings.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.def)

set_module_type(windows.ui win32dll)
target_link_libraries(windows.ui wine uuid)
add_importlibs(windows.ui combase advapi32 user32 msvcrt kernel32 ntdll)
add_dependencies(windows.ui psdk wineheaders)
add_cd_file(TARGET windows.ui DESTINATION reactos/system32 FOR all)
