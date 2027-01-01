
list(APPEND SOURCE
    create.c
    driver.c
    file.c
    info.c
    queue.c
    driver.h
    smb2rdr.h)

add_library(smb2rdr MODULE ${SOURCE} smb2rdr.rc)
set_module_type(smb2rdr kernelmodedriver)
target_link_libraries(smb2rdr ${PSEH_LIB})
add_importlibs(smb2rdr ntoskrnl hal)
add_cd_file(TARGET smb2rdr DESTINATION reactos/system32/drivers FOR all)
add_registry_inf(smb2rdr_reg.inf)
