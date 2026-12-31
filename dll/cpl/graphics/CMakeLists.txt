
spec2def(graphics.cpl graphics.spec)
add_rc_deps(graphics.rc ${REACTOS_SOURCE_DIR}/base/applications/overpaw/res/overpaw.ico)
add_library(graphics MODULE graphics.c graphics.rc ${CMAKE_CURRENT_BINARY_DIR}/graphics.def)
set_module_type(graphics cpl UNICODE)
add_importlibs(graphics shell32 user32 msvcrt kernel32)
add_cd_file(TARGET graphics DESTINATION reactos/system32 FOR all)
