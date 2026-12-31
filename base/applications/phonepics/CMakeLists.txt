
list(APPEND SOURCE
    main.cpp
    phone.cpp
    ptp.cpp
    precomp.h)

add_executable(phonepics ${SOURCE} phonepics.rc)
target_link_libraries(phonepics pawui uuid cpprt)
set_module_type(phonepics win32gui UNICODE)
add_importlibs(phonepics gdiplus winusb setupapi uxtheme advapi32 user32 gdi32 shell32 shlwapi ole32 msvcrt kernel32 ntdll)
add_pch(phonepics precomp.h SOURCE)
add_cd_file(TARGET phonepics DESTINATION reactos/system32 FOR all)

# the build doesn't notice changed texts by itself
set_source_files_properties(phonepics.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h")
