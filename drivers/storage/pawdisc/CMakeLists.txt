include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos)

add_library(pawdisc MODULE pawdisc.c scsi.c pawdisc.rc)
set_module_type(pawdisc kernelmodedriver)
target_link_libraries(pawdisc sptilib ${PSEH_LIB})
add_importlibs(pawdisc ntoskrnl hal)
add_cd_file(TARGET pawdisc DESTINATION reactos/system32/drivers FOR all)
