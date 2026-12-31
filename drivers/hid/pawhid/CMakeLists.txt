include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos)

add_library(pawhidbus MODULE pawhidbus.c pawhidbus.rc)
set_module_type(pawhidbus kernelmodedriver)
if(GRAFT_DEBUGCON)
    target_compile_definitions(pawhidbus PRIVATE PAWHID_DEBUGCON)
endif()
add_importlibs(pawhidbus ntoskrnl hal)
add_cd_file(TARGET pawhidbus DESTINATION reactos/system32/drivers NO_CAB FOR all)

add_library(pawhid MODULE pawhid.c pawhid.rc)
set_module_type(pawhid kernelmodedriver)
add_importlibs(pawhid hidclass ntoskrnl hal)
add_cd_file(TARGET pawhid DESTINATION reactos/system32/drivers NO_CAB FOR all)
