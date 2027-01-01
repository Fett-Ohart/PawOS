
list(APPEND SOURCE
    devices.c
    engine.c
    main.c
    pnp_list_manager.c
    pnp_list_lock.c
    pnp.c
    remember.c
    services.c
    surround.c
    audiosrv.h
    devices.h
    remember.h
    surround.h)

set_source_files_properties(audiosrv.rc PROPERTIES OBJECT_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/surround/sadie-ii-d1.f32)

add_executable(audiosrv ${SOURCE} audiosrv.rc)
set_module_type(audiosrv win32cui UNICODE)
add_importlibs(audiosrv advapi32 user32 setupapi msvcrt kernel32 ntdll)
add_pch(audiosrv audiosrv.h SOURCE)
add_cd_file(TARGET audiosrv DESTINATION reactos/system32 FOR all)
