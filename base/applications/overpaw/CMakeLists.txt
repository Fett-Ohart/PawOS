
list(APPEND SOURCE
    main.c
    ui.c
    skin.c
    pages.c
    draw.c
    cards.c
    games.c
    system.c
    card.c
    engine.c
    pretend.c
    driver.c
    maker.c
    rules.c
    radeon.c
    makerapp.c
    link.c
    overpaw.h)

file(GLOB overpaw_rc_deps res/*.*)
add_rc_deps(overpaw.rc ${overpaw_rc_deps})
add_executable(overpaw ${SOURCE} overpaw.rc)
set_module_type(overpaw win32gui UNICODE)
target_link_libraries(overpaw pawui uuid ${PSEH_LIB})
add_importlibs(overpaw setupapi uxtheme gdiplus ole32 advapi32 comdlg32 shell32 user32 gdi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET overpaw DESTINATION reactos/system32 FOR all)

# The service that changes real cards, and puts them back whatever crashes
add_executable(overpawhelper helper.c hands.c driver.c card.c engine.c overpaw.h helper.h)
set_module_type(overpawhelper win32gui UNICODE)
target_link_libraries(overpawhelper uuid)
add_importlibs(overpawhelper setupapi advapi32 user32 msvcrt kernel32 ntdll)
add_cd_file(TARGET overpawhelper DESTINATION reactos/system32 FOR all)
