
add_executable(pawforum
    core/json.c
    core/words.c
    net.c
    window.cpp
    pawforum.rc)

if(NOT MSVC)
    # the core also gets tested on other computers, where these names are the normal ones
    target_compile_definitions(pawforum PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

target_link_libraries(pawforum pawui uuid cpprt)
set_module_type(pawforum win32gui UNICODE)
add_importlibs(pawforum wininet crypt32 advapi32 uxtheme user32 gdi32 shell32 comctl32 msvcrt kernel32 ntdll)
add_dependencies(pawforum psdk)
add_cd_file(TARGET pawforum DESTINATION reactos/system32 FOR all)

set_source_files_properties(pawforum.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h")
