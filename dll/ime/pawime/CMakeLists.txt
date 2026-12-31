
spec2def(pawime.ime pawime.spec)

list(APPEND SOURCE
    dict.c
    engine.c
    letters.c
    pawime.c
    ui.c
    pawime.h)

add_rc_deps(pawime.rc ${CMAKE_CURRENT_SOURCE_DIR}/lang/paw.rc)

add_library(pawime MODULE
    ${SOURCE}
    pawime.rc
    ${CMAKE_CURRENT_BINARY_DIR}/pawime.def)
set_module_type(pawime win32dll UNICODE)
set_target_properties(pawime PROPERTIES SUFFIX ".ime")
# The tables in letters.c are written in the letters themselves
target_compile_options(pawime PRIVATE $<$<COMPILE_LANG_AND_ID:C,GNU,Clang>:-finput-charset=UTF-8>
                                      $<$<COMPILE_LANG_AND_ID:C,MSVC>:/utf-8>)
target_link_libraries(pawime pawui)
add_importlibs(pawime user32 gdi32 imm32 msvcrt kernel32 ntdll)
add_delay_importlibs(pawime uxtheme)
add_cd_file(TARGET pawime DESTINATION reactos/system32 FOR all)

# One place for all programs: 32-bit ones would look into SysWOW64 instead of system32
foreach(_file ja zh tw ko)
    add_cd_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/dict/pawime_${_file}.dic" DESTINATION reactos/ime FOR all)
endforeach()
