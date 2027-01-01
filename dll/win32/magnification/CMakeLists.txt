
spec2def(magnification.dll magnification.spec)
add_library(magnification MODULE magnification.c ${CMAKE_CURRENT_BINARY_DIR}/magnification.def)
set_module_type(magnification win32dll ENTRYPOINT 0)
add_importlibs(magnification user32 kernel32)
add_cd_file(TARGET magnification DESTINATION reactos/system32 FOR all)
