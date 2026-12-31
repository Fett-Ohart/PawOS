
include_directories(BEFORE shim ../jbig)

list(APPEND SOURCE
    driver.c
    zjs.c hp.c xqx.c lava.c qpdl.c slx.c hiperc.c oak.c ddst.c hbpl2.c
    ../common/pawdrv.c
    ../jbig/jbig.c
    ../jbig/jbig_ar.c)

add_executable(prn_foo2zjs ${SOURCE})
if(MSVC)
    target_compile_options(prn_foo2zjs PRIVATE /w)
else()
    # foo2zjs as it is
    target_compile_options(prn_foo2zjs PRIVATE -w)
endif()
set_module_type(prn_foo2zjs win32cui)
add_importlibs(prn_foo2zjs msvcrt kernel32)
add_cd_file(TARGET prn_foo2zjs DESTINATION reactos/system32 FOR all)
