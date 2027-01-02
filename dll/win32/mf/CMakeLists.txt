
remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})

add_definitions(
    -D__WINESRC__
    -D__ROS_LONG64__
    -D_WIN32_WINNT=0xA00
    -DWINVER=0xA00
    -Dwcstoull=_wcstoui64)

spec2def(mf.dll mf.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    clock.c
    copier.c
    evr.c
    main.c
    network.c
    quality.c
    sac.c
    samplegrabber.c
    sar.c
    scheme_handler.c
    session.c
    topology.c
    topology_loader.c
    transcode.c
    video_capture.c
    ${CMAKE_CURRENT_BINARY_DIR}/mf_stubs.c)

add_library(mf MODULE
    ${SOURCE}
    mf.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mf.def)

set_module_type(mf win32dll)
target_link_libraries(mf pawcamlib wine wine_dll_canunload wine_dll_register uuid mfuuid strmiids ksguid dxguid)
add_delay_importlibs(mf urlmon wininet bcrypt)
add_importlibs(mf mfplat advapi32 ole32 user32 shlwapi msvcrt kernel32_vista kernel32 ntdll)
add_dependencies(mf wineheaders psdk d3d_idl_headers)
add_cd_file(TARGET mf DESTINATION reactos/system32 FOR all)
set_wine_module(mf)
