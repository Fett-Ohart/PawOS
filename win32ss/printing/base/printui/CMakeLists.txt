
spec2def(printui.dll printui.spec)

list(APPEND SOURCE
    printui.c
    queue.c
    rasterdrv.c
    ${CMAKE_CURRENT_BINARY_DIR}/printui_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/printui.def)

add_library(printui MODULE ${SOURCE} printui.rc)
set_module_type(printui win32dll)
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos)
target_link_libraries(printui wine)
add_importlibs(printui winspool comctl32 comdlg32 gdi32 user32 shell32 msvcrt kernel32 ntdll)
add_cd_file(TARGET printui DESTINATION reactos/system32 FOR all)
set_wine_module(printui)
