
list(APPEND SOURCE
    canvas.cpp
    clip.cpp
    drives.cpp
    find.cpp
    insert.cpp
    main.cpp
    pack.cpp
    rename.cpp
    shot.cpp
    volume.cpp
    zones.cpp
    precomp.h)

add_executable(pawkit ${SOURCE} pawkit.rc)
target_link_libraries(pawkit uuid cppstl)
set_target_cpp_properties(pawkit WITH_EXCEPTIONS)
set_module_type(pawkit win32gui UNICODE)
add_delay_importlibs(pawkit gdiplus version winmm)
add_dependencies(pawkit psdk)
add_importlibs(pawkit advapi32 user32 gdi32 shell32 shlwapi comctl32 ole32 msvcrt kernel32 ntdll)
add_pch(pawkit precomp.h SOURCE)
add_cd_file(TARGET pawkit DESTINATION reactos/system32 FOR all)

# its own program, so a broken file can't take anything else down
add_executable(pawpeek canvas.cpp peek.cpp smaller.cpp pawpeek.rc)
target_link_libraries(pawpeek uuid cpprt)
set_module_type(pawpeek win32gui UNICODE)
add_importlibs(pawpeek gdiplus version user32 gdi32 shell32 shlwapi comctl32 ole32 msvcrt kernel32 ntdll)
add_cd_file(TARGET pawpeek DESTINATION reactos/system32 FOR all)

# the only one that goes online, and only when it is asked to
add_executable(pawupdate update.cpp pawupdate.rc)
target_link_libraries(pawupdate uuid)
set_module_type(pawupdate win32gui UNICODE)
add_importlibs(pawupdate wininet user32 gdi32 shell32 shlwapi comctl32 msvcrt kernel32)
add_cd_file(TARGET pawupdate DESTINATION reactos/system32 FOR all)

# the build doesn't notice changed texts by itself
set_source_files_properties(pawkit.rc pawpeek.rc pawupdate.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h")
