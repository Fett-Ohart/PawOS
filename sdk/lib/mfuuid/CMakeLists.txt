
remove_definitions(-D_WIN32_WINNT=${REACTOS_TARGET_NT} -DWINVER=${REACTOS_TARGET_NT})
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)
add_library(mfuuid mfplay.c mfuuid.c)
add_dependencies(mfuuid psdk wineheaders d3d_idl_headers)
