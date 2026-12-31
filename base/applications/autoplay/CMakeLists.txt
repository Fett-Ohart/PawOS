
add_executable(autoplay main.cpp look.cpp autoplay.rc)
target_link_libraries(autoplay pawui uuid cpprt)
set_module_type(autoplay win32gui UNICODE)
add_importlibs(autoplay uxtheme advapi32 user32 gdi32 shell32 shlwapi ole32 msvcrt kernel32 ntdll)
add_cd_file(TARGET autoplay DESTINATION reactos/system32 FOR all)

# the build doesn't notice changed texts by itself
set_source_files_properties(autoplay.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h")
