
remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})

add_definitions(
    -D__WINESRC__
    -D__ROS_LONG64__
    -D_WIN32_WINNT=0xA00
    -DWINVER=0xA00
    -DUSE_NEW_WINE_REGISTER_RESOURCES)

spec2def(evr.dll evr.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    evr.c
    main.c
    mixer.c
    presenter.c
    sample.c
    ${CMAKE_CURRENT_BINARY_DIR}/evr_stubs.c)

add_idl_headers(evr_idlheader evr_classes.idl)

add_library(evr MODULE
    ${SOURCE}
    evr.rc
    ${CMAKE_CURRENT_BINARY_DIR}/evr.def)
add_idl_reg_scripts(evr registry evr_classes.idl)

set_module_type(evr win32dll)
target_link_libraries(evr wine wine_dll_canunload wine_dll_register strmbase strmiids mfuuid uuid dxguid)
add_importlibs(evr mfplat d3d9 dxva2 ole32 oleaut32 user32 msvcrt kernel32_vista kernel32 ntdll)
add_dependencies(evr wineheaders psdk d3d_idl_headers evr_idlheader)
add_cd_file(TARGET evr DESTINATION reactos/system32 FOR all)
set_wine_module(evr)
