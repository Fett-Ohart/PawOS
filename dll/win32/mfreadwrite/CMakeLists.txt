
remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})

add_definitions(
    -D__WINESRC__
    -D__ROS_LONG64__
    -D_WIN32_WINNT=0xA00
    -DWINVER=0xA00)

spec2def(mfreadwrite.dll mfreadwrite.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    reader.c
    writer.c
    ${CMAKE_CURRENT_BINARY_DIR}/mfreadwrite_stubs.c)

add_library(mfreadwrite MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/mfreadwrite.def)

add_idl_reg_scripts(mfreadwrite registry mf_classes.idl)

set_module_type(mfreadwrite win32dll)
target_link_libraries(mfreadwrite pathcch_static wine wine_dll_canunload wine_dll_register mfuuid uuid dxguid)
add_delay_importlibs(mfreadwrite mf)
add_importlibs(mfreadwrite mfplat ole32 msvcrt kernel32_vista kernel32 ntdll)
add_dependencies(mfreadwrite wineheaders psdk d3d_idl_headers)
add_cd_file(TARGET mfreadwrite DESTINATION reactos/system32 FOR all)
set_wine_module(mfreadwrite)
