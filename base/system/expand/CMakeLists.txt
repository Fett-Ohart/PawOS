
add_executable(expand expand.c expand.rc)
set_module_type(expand win32cui UNICODE)
add_importlibs(expand lz32 setupapi shlwapi user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET expand DESTINATION reactos/system32 FOR all)
