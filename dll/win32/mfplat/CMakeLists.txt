
remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})

add_definitions(
    -D__WINESRC__
    -D__ROS_LONG64__
    -D_WIN32_WINNT=0xA00
    -DWINVER=0xA00)

spec2def(mfplat.dll mfplat.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    buffer.c
    main.c
    mediatype.c
    queue.c
    sample.c
    ${CMAKE_CURRENT_BINARY_DIR}/mfplat_stubs.c)

add_library(mfplat MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/mfplat.def)

set_module_type(mfplat win32dll)
target_link_libraries(mfplat pathcch_static wine dmoguids mfuuid uuid dxguid)
add_delay_importlibs(mfplat bcrypt)
add_importlibs(mfplat advapi32 advapi32_vista ole32 propsys shlwapi rtworkq msvcrt kernel32_vista kernel32 ntdll)
add_dependencies(mfplat wineheaders psdk d3d_idl_headers)
add_cd_file(TARGET mfplat DESTINATION reactos/system32 FOR all)
set_wine_module(mfplat)
