
list(APPEND SOURCE
    common/entropy_common.c
    common/error_private.c
    common/fse_decompress.c
    common/xxhash.c
    common/zstd_common.c
    decompress/huf_decompress.c
    decompress/zstd_ddict.c
    decompress/zstd_decompress.c
    decompress/zstd_decompress_block.c)

add_library(zstd STATIC ${SOURCE})
target_compile_definitions(zstd PRIVATE ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0 ZSTD_TRACE=0)
target_include_directories(zstd PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(zstd psdk)
