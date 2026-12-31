add_executable(rasdial rasdial.c rasdial.rc)
set_module_type(rasdial win32cui UNICODE)
add_importlibs(rasdial rasapi32 msvcrt kernel32)
add_cd_file(TARGET rasdial DESTINATION reactos/system32 FOR all)
