
# From Wine 9.0
remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})
add_definitions(-D_WIN32_WINNT=0x600 -D__WINESRC__ -D__ROS_LONG64__)
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/wine)

spec2def(webservices.dll webservices.spec ADD_IMPORTLIB)

add_library(webservices MODULE
    channel.c error.c heap.c listener.c msg.c proxy.c reader.c string.c url.c writer.c
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/webservices_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/webservices.def)

set_module_type(webservices win32dll)
target_link_libraries(webservices wine uuid)
add_importlibs(webservices winhttp rpcrt4 user32 ws2_32 kernel32_vista msvcrt kernel32 ntdll)
add_cd_file(TARGET webservices DESTINATION reactos/system32 FOR all)
