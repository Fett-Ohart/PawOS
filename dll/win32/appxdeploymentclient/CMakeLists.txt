
add_definitions(-D__WINESRC__)
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/winrt)

spec2def(appxdeploymentclient.dll appxdeploymentclient.spec)

add_library(appxdeploymentclient MODULE
    deploy.cpp
    main.cpp
    manifest.cpp
    store.cpp
    uri.cpp
    verify.cpp
    winrt.cpp
    xml.cpp
    zip.cpp
    appxdeploymentclient.rc
    ${CMAKE_CURRENT_BINARY_DIR}/appxdeploymentclient.def)

set_module_type(appxdeploymentclient win32dll UNICODE)
target_link_libraries(appxdeploymentclient zlib cpprt atl_classes wine uuid)
add_importlibs(appxdeploymentclient combase xmllite crypt32 urlmon shell32 shlwapi ole32 oleaut32 user32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(appxdeploymentclient psdk wineheaders)
add_cd_file(TARGET appxdeploymentclient DESTINATION reactos/system32 FOR all)
