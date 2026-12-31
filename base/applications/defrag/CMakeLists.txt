
include_directories(${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)

add_library(defragengine engine.c)
add_dependencies(defragengine psdk)

add_executable(dfrgui dfrgui.c dfrgui.rc)
set_module_type(dfrgui win32gui UNICODE)
target_link_libraries(dfrgui defragengine pawui)
add_importlibs(dfrgui uxtheme shlwapi advapi32 gdi32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET dfrgui DESTINATION reactos/system32 FOR all)

add_executable(defrag defrag.c defrag.rc)
set_module_type(defrag win32cui UNICODE)
target_link_libraries(defrag defragengine)
add_importlibs(defrag shlwapi advapi32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET defrag DESTINATION reactos/system32 FOR all)

add_cd_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/dfrg.msc" DESTINATION reactos/system32 FOR all)
