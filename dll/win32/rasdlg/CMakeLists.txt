spec2def(rasdlg.dll rasdlg.spec ADD_IMPORTLIB)

include_directories(BEFORE ${REACTOS_SOURCE_DIR}/base/services/pawvpn)

list(APPEND SOURCE
    dial.c
    entry.c
    phonebook.c
    rasdlg.c
    status.c
    wizard.c
    ${REACTOS_SOURCE_DIR}/base/services/pawvpn/wgconf.c
    rasdlg.rc
    ${CMAKE_CURRENT_BINARY_DIR}/rasdlg_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/rasdlg.def)

add_rc_deps(rasdlg.rc ${CMAKE_CURRENT_SOURCE_DIR}/lang/paw.rc ${CMAKE_CURRENT_SOURCE_DIR}/resource.h)
add_library(rasdlg MODULE ${SOURCE})
set_module_type(rasdlg win32dll UNICODE)
target_link_libraries(rasdlg wine uuid)
add_importlibs(rasdlg rasapi32 comdlg32 comctl32 shell32 shlwapi ole32 advapi32 user32 gdi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET rasdlg DESTINATION reactos/system32 FOR all)
