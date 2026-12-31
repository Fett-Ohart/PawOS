
file(GLOB mstsc_rc_deps res/*.ico)
add_rc_deps(mstsc.rc ${mstsc_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/lang/paw.rc)
add_executable(mstsc mstsc.c pages.c rdpfile.c mstsc.rc)
set_module_type(mstsc win32gui UNICODE)
target_link_libraries(mstsc pawui)
add_importlibs(mstsc uxtheme msimg32 user32 gdi32 comctl32 comdlg32 advapi32 ole32 shell32 shlwapi msvcrt kernel32)
add_cd_file(TARGET mstsc DESTINATION reactos/system32 FOR all)

# The engine is FreeRDP, built by engine/build.sh (needs the net, about 10 minutes) and not by this file.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/engine/bin/pawrdp.exe)
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/engine/bin/pawrdp.exe DESTINATION reactos/system32 FOR all)
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/engine/bin/pawrdp-licenses.txt DESTINATION reactos/system32 FOR all)
elseif(NOT WOW64_GUEST)
    message(WARNING "Remote Desktop has no engine: run base/applications/mstsc/engine/build.sh first, or this PawOS can't connect to other PCs.")
endif()
