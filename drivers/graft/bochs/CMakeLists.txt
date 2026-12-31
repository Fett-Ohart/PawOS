add_grafted_video_driver(lxbochs
    DESCRIPTION "Bochs/QEMU graphics (Linux bochs driver, grafted)"
    RC lxbochs.rc
    LINUX drivers/gpu/drm/tiny/bochs.c)

if(GRAFT_BOCHS)
    add_cd_file(TARGET lxbochs DESTINATION reactos/system32/drivers FOR all)
    add_registry_inf(lxbochs_reg.inf)
    add_driver_inf(lxbochs lxbochs.inf)
endif()
