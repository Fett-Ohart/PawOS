
add_library(pawpaths_sys MODULE pawpaths.c placed.c pawpaths.rc)
set_module_type(pawpaths_sys kernelmodedriver)
set_target_properties(pawpaths_sys PROPERTIES OUTPUT_NAME pawpaths)
add_importlibs(pawpaths_sys ntoskrnl hal)
add_cd_file(TARGET pawpaths_sys DESTINATION reactos/system32/drivers FOR all)
add_registry_inf(pawpaths_reg.inf)
