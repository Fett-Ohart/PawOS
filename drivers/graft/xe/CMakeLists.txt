# xe, Linux's driver for Intel's newest graphics chips. Its files aren't kept here yet: fetch a Linux, then
#   python3 tools/new-linux.py try LINUX --with-xe
#   python3 tools/new-linux.py join LINUX /some/where/xe.obj
# and build with -DGRAFT_XE=/some/where/xe.obj. No firmware comes with it.
if(GRAFT_XE)
    set_source_files_properties(${GRAFT_XE} PROPERTIES EXTERNAL_OBJECT TRUE)
    add_grafted_driver(lxxe plain/plain_glue.c ${GRAFT_XE} lxxe.rc "Intel graphics, newest chips (Linux xe driver, grafted)")
    # the same as a graphics driver for NT's desktop
    add_grafted_driver(lxxev video/video_glue.c ${GRAFT_XE} lxxe.rc "Intel graphics, newest chips (Linux xe driver, grafted)" videoprt)
endif()
