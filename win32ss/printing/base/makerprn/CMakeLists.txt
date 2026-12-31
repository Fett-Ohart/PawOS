
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos)

add_executable(makerprn makerprn.c eng.c install.c)
# No heed to console windows: the spooler starts it, and its answers go through pipes
set_module_type(makerprn win32cui UNICODE)
add_importlibs(makerprn winspool setupapi gdi32 user32 advapi32 psapi msvcrt kernel32 ntdll)
add_cd_file(TARGET makerprn DESTINATION reactos/system32 FOR all)
