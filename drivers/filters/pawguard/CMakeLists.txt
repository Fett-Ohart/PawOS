
add_library(pawguard_sys MODULE pawguard.c pawguard.rc)
set_module_type(pawguard_sys kernelmodedriver)
set_target_properties(pawguard_sys PROPERTIES OUTPUT_NAME pawguard)
add_importlibs(pawguard_sys ntoskrnl hal)
add_cd_file(TARGET pawguard_sys DESTINATION reactos/system32/drivers FOR all)
add_registry_inf(pawguard_reg.inf)
