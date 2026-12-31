
# The sound codec of Bluetooth headphones: BlueZ's libsbc 2.1, unchanged. The files for processors we don't build for compile to nothing
add_library(sbc
    sbc.c
    sbc_primitives.c
    sbc_primitives_mmx.c
    sbc_primitives_sse.c)
target_include_directories(sbc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(NOT MSVC)
    target_compile_options(sbc PRIVATE -O2 -w -include stdint.h)
endif()
add_dependencies(sbc psdk)
