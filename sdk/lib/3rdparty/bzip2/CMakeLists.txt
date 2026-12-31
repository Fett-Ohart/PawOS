
list(APPEND SOURCE
    blocksort.c
    bzlib.c
    compress.c
    crctable.c
    decompress.c
    huffman.c
    randtable.c)

add_library(bzip2 STATIC ${SOURCE})
target_compile_definitions(bzip2 PRIVATE BZ_NO_STDIO)
if(NOT MSVC)
    # nBytes in compress.c only feeds a message we leave out
    target_compile_options(bzip2 PRIVATE -Wno-unused-but-set-variable)
endif()
target_include_directories(bzip2 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(bzip2 psdk)
