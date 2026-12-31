
include_directories(${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)
add_library(driveteam driveteam.c)
target_link_libraries(driveteam btrfslib)
add_dependencies(driveteam psdk)

include_directories(${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)
add_library(teamdlg teamdlg.c)
target_link_libraries(teamdlg driveteam)
add_dependencies(teamdlg psdk)
