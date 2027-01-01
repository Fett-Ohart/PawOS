add_library(pawtpm MODULE pawtpm.c chip.c space.c pawtpm.h pawtpm.rc)
set_module_type(pawtpm kernelmodedriver)
add_importlibs(pawtpm ntoskrnl hal)
add_cd_file(TARGET pawtpm DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(pawtpm pawtpm.inf)

# Not on the disc: ninja tpmtest
add_executable(tpmtest EXCLUDE_FROM_ALL test/tpmtest.c)
set_module_type(tpmtest win32cui)
add_importlibs(tpmtest tbs msvcrt kernel32 ntdll)
