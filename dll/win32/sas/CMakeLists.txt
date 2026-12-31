
spec2def(sas.dll sas.spec)
add_library(sas MODULE sas.c ${CMAKE_CURRENT_BINARY_DIR}/sas.def)
set_module_type(sas win32dll ENTRYPOINT 0)
add_importlibs(sas kernel32)
add_cd_file(TARGET sas DESTINATION reactos/system32 FOR all)
