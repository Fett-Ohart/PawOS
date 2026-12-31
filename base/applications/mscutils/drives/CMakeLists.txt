include_directories(${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)

add_executable(drives drives.c drives.rc)
set_module_type(drives win32gui UNICODE)
target_link_libraries(drives teamdlg driveteam btrfslib)
add_importlibs(drives comctl32 shell32 shlwapi user32 gdi32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET drives DESTINATION reactos/system32 FOR all)
