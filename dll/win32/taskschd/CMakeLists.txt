
spec2def(taskschd.dll taskschd.spec)
add_typelib(taskschd_tlb.idl)
generate_idl_iids(${REACTOS_SOURCE_DIR}/sdk/include/psdk/taskschd.idl)
set_source_files_properties(taskschd.rc PROPERTIES
    OBJECT_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/taskschd_tlb.tlb)

add_library(taskschd MODULE
    actions.cpp
    definition.cpp
    main.cpp
    service.cpp
    triggers.cpp
    taskschd.rc
    ${CMAKE_CURRENT_BINARY_DIR}/taskschd_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/taskschd.def)

add_dependencies(taskschd stdole2 pawtask_client_header)
set_module_type(taskschd win32dll UNICODE)
target_link_libraries(taskschd pawtaskc pawtasks wine uuid)
add_importlibs(taskschd ole32 oleaut32 rpcrt4 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET taskschd DESTINATION reactos/system32 FOR all)
