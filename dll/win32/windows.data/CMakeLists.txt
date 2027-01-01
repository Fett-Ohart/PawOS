
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/wine)
spec2def(windows.data.dll windows.data.spec)

add_library(windows.data MODULE
    json.cpp
    xml.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/windows.data.def)

set_module_type(windows.data win32dll)
target_link_libraries(windows.data wine uuid cpprt)
add_importlibs(windows.data combase ole32 oleaut32 msvcrt kernel32 ntdll)
add_dependencies(windows.data psdk wineheaders)
add_cd_file(TARGET windows.data DESTINATION reactos/system32 FOR all)
