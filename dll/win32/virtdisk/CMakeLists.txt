
# The .spec file comes from Wine 9.0
add_definitions(-D__WINESRC__ -D__ROS_LONG64__)
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/wine ${REACTOS_SOURCE_DIR}/sdk/include/reactos)

spec2def(virtdisk.dll virtdisk.spec ADD_IMPORTLIB)

add_library(virtdisk MODULE
    iso.c
    virtdisk_ros.c
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/virtdisk.def)

set_module_type(virtdisk win32dll)
target_link_libraries(virtdisk wine)
add_importlibs(virtdisk user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET virtdisk DESTINATION reactos/system32 FOR all)
