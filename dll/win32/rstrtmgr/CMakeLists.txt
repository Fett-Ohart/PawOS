
spec2def(rstrtmgr.dll rstrtmgr.spec ADD_IMPORTLIB)

add_library(rstrtmgr MODULE
    rstrtmgr.c
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/rstrtmgr.def)

set_module_type(rstrtmgr win32dll UNICODE)
add_importlibs(rstrtmgr version user32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET rstrtmgr DESTINATION reactos/system32 FOR all)
