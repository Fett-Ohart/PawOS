
add_executable(credits WIN32 credits.c credits.rc)
set_module_type(credits win32gui UNICODE)
add_importlibs(credits comctl32 shell32 shlwapi gdi32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET credits DESTINATION reactos/system32 FOR all)

# One text file for each project, and the long licenses that many of them share.
# To thank another project, drop a file in "projects" (see README.md).
file(GLOB CREDITS_PROJECTS ${CMAKE_CURRENT_SOURCE_DIR}/projects/*.txt)
foreach(_file ${CREDITS_PROJECTS})
    add_cd_file(FILE ${_file} DESTINATION reactos/credits FOR all)
endforeach()

file(GLOB CREDITS_LICENSES ${CMAKE_CURRENT_SOURCE_DIR}/licenses/*.txt)
foreach(_file ${CREDITS_LICENSES})
    add_cd_file(FILE ${_file} DESTINATION reactos/credits/licenses FOR all)
endforeach()
