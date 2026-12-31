
list(APPEND SOURCE
    check/check.c
    check/crc32_fast.c
    check/crc64_fast.c
    check/sha256.c
    common/alone_decoder.c
    common/block_decoder.c
    common/block_header_decoder.c
    common/block_util.c
    common/common.c
    common/filter_common.c
    common/filter_decoder.c
    common/filter_flags_decoder.c
    common/index_hash.c
    common/lzip_decoder.c
    common/stream_decoder.c
    common/stream_flags_common.c
    common/stream_flags_decoder.c
    common/vli_decoder.c
    common/vli_size.c
    delta/delta_common.c
    delta/delta_decoder.c
    lz/lz_decoder.c
    lzma/lzma2_decoder.c
    lzma/lzma_decoder.c
    simple/arm.c
    simple/arm64.c
    simple/armthumb.c
    simple/ia64.c
    simple/powerpc.c
    simple/riscv.c
    simple/simple_coder.c
    simple/simple_decoder.c
    simple/sparc.c
    simple/x86.c)

add_library(liblzma STATIC ${SOURCE})
target_compile_definitions(liblzma
    PRIVATE HAVE_CONFIG_H TUKLIB_SYMBOL_PREFIX=lzma_
    PUBLIC LZMA_API_STATIC)
target_include_directories(liblzma
    PRIVATE . api check common common_src delta lz lzma rangecoder simple
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/api)
if(NOT MSVC)
    target_compile_options(liblzma PRIVATE -std=gnu99 -Wno-unused-function)
endif()
add_dependencies(liblzma psdk)
