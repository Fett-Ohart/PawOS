
include_directories(BEFORE shim)

file(GLOB HPCUPS_SOURCE src/*.cpp)
add_executable(prn_hpcups driver.cc ${HPCUPS_SOURCE} ../common/pawdrv.c)
target_compile_definitions(prn_hpcups PRIVATE APDK_LITTLE_ENDIAN)
if(MSVC)
    target_compile_options(prn_hpcups PRIVATE /w)
else()
    # HP's own code, as it is
    target_compile_options(prn_hpcups PRIVATE -w)
endif()
set_module_type(prn_hpcups win32cui)
target_link_libraries(prn_hpcups cppstl)
set_target_cpp_properties(prn_hpcups WITH_EXCEPTIONS)
add_importlibs(prn_hpcups msvcrt kernel32)
add_cd_file(TARGET prn_hpcups DESTINATION reactos/system32 FOR all)
