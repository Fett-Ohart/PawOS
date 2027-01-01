
# Only the reading half of libavif, taught to read HEIC, too. README.pawos says what's changed and how to update it.
# There are no decoders in here: src/pawos_extras.c loads them, if the user has them.

list(APPEND SOURCE
    src/alpha.c
    src/avif.c
    src/codec_dav1d.c
    src/codec_libde265.c
    src/colr.c
    src/colrconvert.c
    src/diag.c
    src/exif.c
    src/gainmap.c
    src/io.c
    src/mem.c
    src/obu.c
    src/pawos_extras.c
    src/properties.c
    src/rawdata.c
    src/read.c
    src/reformat.c
    src/reformat_libsharpyuv.c
    src/reformat_libyuv.c
    src/sampletransform.c
    src/scale.c
    src/stream.c
    src/utils.c
    third_party/libyuv/source/planar_functions.c
    third_party/libyuv/source/row_common.c
    third_party/libyuv/source/scale.c
    third_party/libyuv/source/scale_any.c
    third_party/libyuv/source/scale_common.c)

add_library(libavif STATIC ${SOURCE})
target_include_directories(libavif PUBLIC include)
target_include_directories(libavif PRIVATE third_party/libyuv/include ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(libavif PRIVATE AVIF_CODEC_DAV1D AVIF_CODEC_LIBDE265 NDEBUG)
if(NOT MSVC)
    # the colors of every dot go through here
    target_compile_options(libavif PRIVATE -O2 -w)
endif()
add_dependencies(libavif psdk)
