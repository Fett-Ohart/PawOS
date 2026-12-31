
remove_definitions(-D_WIN32_WINNT=0x502)
add_definitions(-D_WIN32_WINNT=0x600)

add_executable(unpack unpack.cpp unpack.rc)
set_module_type(unpack win32gui UNICODE)
target_link_libraries(unpack libarchive cpprt atl_classes uuid)
set_target_cpp_properties(unpack WITH_EXCEPTIONS)
add_importlibs(unpack mbedtls bcrypt shell32 shlwapi ole32 user32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET unpack DESTINATION reactos/system32 FOR all)
