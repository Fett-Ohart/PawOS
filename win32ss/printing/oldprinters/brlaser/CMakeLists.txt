
add_executable(prn_brlaser driver.cc src/job.cc src/line.cc ../common/pawdrv.c)
set_module_type(prn_brlaser win32cui)
target_link_libraries(prn_brlaser cppstl)
set_target_cpp_properties(prn_brlaser WITH_EXCEPTIONS)
add_importlibs(prn_brlaser msvcrt kernel32)
add_cd_file(TARGET prn_brlaser DESTINATION reactos/system32 FOR all)
