
# The Speech API from Wine 12.0-rc3. What PawOS changed in it: see README.md
spec2def(sapi.dll sapi.spec)

list(APPEND SOURCE
    async.c
    automation.c
    dispatch.c
    mmaudio.c
    resource.c
    stream.c
    token.c
    tts.c
    xml.c)

# Defines the ids with initguid.h
list(APPEND PCH_SKIP_SOURCE
    main.c)

set_source_files_properties(sapi.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/sapi.rgs)

add_library(sapi MODULE
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    sapi.rc
    ${CMAKE_CURRENT_BINARY_DIR}/sapi_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/sapi.def)

set_module_type(sapi win32dll)
add_idl_reg_scripts(sapi registry sapi_classes.idl)
add_idl_reg_scripts(sapi regtypelib sapi_typelib.idl)
target_link_libraries(sapi uuid wine wine_dll_register wine_dll_canunload oldnames)
add_importlibs(sapi ole32 oleaut32 shlwapi user32 advapi32 advapi32_vista winmm msvcrt kernel32_vista kernel32 ntdll)
add_dependencies(sapi psdk stdole2)
add_pch(sapi precomp.h "${PCH_SKIP_SOURCE}")
add_cd_file(TARGET sapi DESTINATION reactos/system32 FOR all)
set_wine_module_FIXME(sapi) # ARRAY_SIZE and CONST_VTABLE
