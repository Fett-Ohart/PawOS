
add_executable(pawshelf games.cpp pawshelf.cpp placed.cpp tidy.cpp pawshelf.rc)
target_link_libraries(pawshelf uuid cppstl)
set_target_cpp_properties(pawshelf WITH_EXCEPTIONS)
set_module_type(pawshelf win32gui UNICODE)
add_dependencies(pawshelf psdk)
add_importlibs(pawshelf advapi32 user32 shell32 shlwapi ole32 msvcrt kernel32 ntdll)
add_cd_file(TARGET pawshelf DESTINATION reactos/system32 FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/tidy.txt DESTINATION reactos/system32 NAME_ON_CD pawtidy.txt FOR all)
