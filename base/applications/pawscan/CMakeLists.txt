include_directories(
    ${REACTOS_SOURCE_DIR}/win32ss/printing/include
    ${REACTOS_SOURCE_DIR}/win32ss/printing/monitors/ippmon)

# Finding devices and talking to them is the same work as in the printer monitor
add_executable(pawscan
    main.c
    escl.c
    save.c
    ${REACTOS_SOURCE_DIR}/win32ss/printing/monitors/ippmon/http.c
    ${REACTOS_SOURCE_DIR}/win32ss/printing/monitors/ippmon/mdns.c
    pawscan.rc)

set_module_type(pawscan win32gui UNICODE)
target_link_libraries(pawscan wine)
add_importlibs(pawscan gdiplus ole32 comdlg32 shlwapi shell32 uxtheme advapi32 user32 gdi32 ws2_32 iphlpapi msvcrt kernel32 ntdll)
add_delay_importlibs(pawscan winhttp)
target_link_libraries(pawscan delayimp)
add_cd_file(TARGET pawscan DESTINATION reactos/system32 FOR all)
