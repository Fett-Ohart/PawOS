
# Only the reading half of libwebp (libwebpdecoder and libwebpdemux). README.pawos says how to update it.

include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR})
add_definitions(-DNDEBUG)

list(APPEND SOURCE
    src/dec/alpha_dec.c
    src/dec/buffer_dec.c
    src/dec/frame_dec.c
    src/dec/idec_dec.c
    src/dec/io_dec.c
    src/dec/quant_dec.c
    src/dec/tree_dec.c
    src/dec/vp8_dec.c
    src/dec/vp8l_dec.c
    src/dec/webp_dec.c
    src/demux/anim_decode.c
    src/demux/demux.c
    src/dsp/alpha_processing.c
    src/dsp/alpha_processing_sse2.c
    src/dsp/cpu.c
    src/dsp/dec.c
    src/dsp/dec_clip_tables.c
    src/dsp/dec_sse2.c
    src/dsp/filters.c
    src/dsp/filters_sse2.c
    src/dsp/lossless.c
    src/dsp/lossless_sse2.c
    src/dsp/rescaler.c
    src/dsp/rescaler_sse2.c
    src/dsp/upsampling.c
    src/dsp/upsampling_sse2.c
    src/dsp/yuv.c
    src/dsp/yuv_sse2.c
    src/utils/bit_reader_utils.c
    src/utils/color_cache_utils.c
    src/utils/filters_utils.c
    src/utils/huffman_utils.c
    src/utils/palette.c
    src/utils/quant_levels_dec_utils.c
    src/utils/random_utils.c
    src/utils/rescaler_utils.c
    src/utils/thread_utils.c
    src/utils/utils.c)

add_library(libwebp STATIC ${SOURCE})
target_include_directories(libwebp INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_dependencies(libwebp psdk)
