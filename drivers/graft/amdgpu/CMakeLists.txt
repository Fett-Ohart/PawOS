# AMD's Linux driver. Its 962 files aren't kept here yet: fetch a Linux, then
#   python3 tools/new-linux.py try LINUX --with-amd
#   python3 tools/new-linux.py join LINUX /some/where/amd.obj
# and build with -DGRAFT_AMD=/some/where/amd.obj. No firmware comes with it.
if(GRAFT_AMD)
    set_source_files_properties(${GRAFT_AMD} PROPERTIES EXTERNAL_OBJECT TRUE)
    add_grafted_driver(lxamdgpu plain/plain_glue.c ${GRAFT_AMD} lxamdgpu.rc "AMD graphics (Linux amdgpu driver, grafted)")
    # the same as a graphics driver for NT's desktop
    add_grafted_driver(lxamdgpuv video/video_glue.c ${GRAFT_AMD} lxamdgpu.rc "AMD graphics (Linux amdgpu driver, grafted)" videoprt)
endif()
