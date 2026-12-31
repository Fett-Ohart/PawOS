# i915, Linux's driver for Intel graphics chips up to about 2024. Its files aren't kept here yet: fetch a Linux, then
#   python3 tools/new-linux.py try LINUX --with-i915
#   python3 tools/new-linux.py join LINUX /some/where/i915.obj
# and build with -DGRAFT_I915=/some/where/i915.obj. No firmware comes with it.
if(GRAFT_I915)
    set_source_files_properties(${GRAFT_I915} PROPERTIES EXTERNAL_OBJECT TRUE)
    add_grafted_driver(lxi915 plain/plain_glue.c ${GRAFT_I915} lxi915.rc "Intel graphics, up to 2024 (Linux i915 driver, grafted)")
    # the same as a graphics driver for NT's desktop
    add_grafted_driver(lxi915v video/video_glue.c ${GRAFT_I915} lxi915.rc "Intel graphics, up to 2024 (Linux i915 driver, grafted)" videoprt)
endif()
