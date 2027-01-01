
add_library(pawguard_sys MODULE judge.c pawguard.c watch.c pawguard.rc)
target_link_libraries(pawguard_sys ${PSEH_LIB})
set_module_type(pawguard_sys kernelmodedriver)
set_target_properties(pawguard_sys PROPERTIES OUTPUT_NAME pawguard)
add_importlibs(pawguard_sys ntoskrnl hal)
add_cd_file(TARGET pawguard_sys DESTINATION reactos/system32/drivers FOR all)
add_registry_inf(pawguard_reg.inf)
