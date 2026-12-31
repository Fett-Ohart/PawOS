
include_directories(BEFORE src ../jbig)

file(GLOB SPLIX_SOURCE src/*.cpp)
add_executable(prn_splix driver.cc ${SPLIX_SOURCE} ../common/pawdrv.c ../jbig/jbig85.c ../jbig/jbig_ar.c)
if(MSVC)
    target_compile_options(prn_splix PRIVATE /w)
else()
    # SpliX as it is
    target_compile_options(prn_splix PRIVATE -w)
endif()
if(WIN32)
    target_compile_definitions(prn_splix PRIVATE strcasecmp=_stricmp)
endif()
set_module_type(prn_splix win32cui)
target_link_libraries(prn_splix cppstl)
set_target_cpp_properties(prn_splix WITH_EXCEPTIONS)
add_importlibs(prn_splix msvcrt kernel32)
add_cd_file(TARGET prn_splix DESTINATION reactos/system32 FOR all)
