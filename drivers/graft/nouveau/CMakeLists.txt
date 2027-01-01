# Nouveau, Linux's open driver for NVIDIA cards. Its files aren't kept here yet: fetch a Linux, then
#   python3 tools/new-linux.py try LINUX --with-nvidia
#   python3 tools/new-linux.py join LINUX /some/where/nouveau.obj
# and build with -DGRAFT_NVIDIA=/some/where/nouveau.obj. No firmware comes with it.
if(GRAFT_NVIDIA)
    set_source_files_properties(${GRAFT_NVIDIA} PROPERTIES EXTERNAL_OBJECT TRUE)
    add_grafted_driver(lxnouveau plain/plain_glue.c ${GRAFT_NVIDIA} lxnouveau.rc "NVIDIA graphics (Linux nouveau driver, grafted)")
    # the same as a graphics driver for NT's desktop
    add_grafted_driver(lxnouveauv video/video_glue.c ${GRAFT_NVIDIA} lxnouveau.rc "NVIDIA graphics (Linux nouveau driver, grafted)" videoprt)
endif()
