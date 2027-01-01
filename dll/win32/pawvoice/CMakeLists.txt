
include_directories(${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/espeak-ng/include)
spec2def(pawvoice.dll pawvoice.spec)

set_source_files_properties(pawvoice.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/pawvoice.rgs)
add_library(pawvoice MODULE
    pawvoice.c
    pawvoice.rc
    ${CMAKE_CURRENT_BINARY_DIR}/pawvoice.def)
set_module_type(pawvoice win32dll UNICODE)
target_link_libraries(pawvoice espeak-ng uuid wine wine_dll_register oldnames)
add_importlibs(pawvoice ole32 user32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(pawvoice psdk)
add_cd_file(TARGET pawvoice DESTINATION reactos/system32 FOR all)
