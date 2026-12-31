
list(APPEND SOURCE
    core/alloc.c
    core/cache.c
    core/dir.c
    core/volume.c
    block.c
    create.c
    dirctl.c
    fcb.c
    info.c
    main.c
    rw.c
    volinfo.c
    volume.c)

add_library(exfat MODULE ${SOURCE} exfat.rc)
set_module_type(exfat kernelmodedriver)
target_link_libraries(exfat ${PSEH_LIB})
add_importlibs(exfat ntoskrnl hal)
add_cd_file(TARGET exfat DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_registry_inf(exfat_reg.inf)
