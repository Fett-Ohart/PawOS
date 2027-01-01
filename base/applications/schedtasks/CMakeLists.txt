
list(APPEND SOURCE
    main.c
    props.c
    util.c
    when.c
    wizard.c
    precomp.h)

add_executable(schedtasks WIN32 ${SOURCE} schedtasks.rc)
add_dependencies(schedtasks pawtask_client_header)
set_module_type(schedtasks win32gui UNICODE)
target_link_libraries(schedtasks pawtaskc pawtasks uuid)
add_importlibs(schedtasks rpcrt4 comdlg32 comctl32 shell32 shlwapi ole32 advapi32 gdi32 user32 msvcrt kernel32 ntdll)

add_cd_file(TARGET schedtasks DESTINATION reactos/system32 FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/taskschd.msc DESTINATION reactos/system32 FOR all)
