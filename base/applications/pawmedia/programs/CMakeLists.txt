# PawOS Player and Reader, a project of its own (see ../CMakeLists.txt).
# To try them on Linux with Wine:
#   cmake -S . -B BUILD -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
#         -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres
cmake_minimum_required(VERSION 3.17)
project(pawmedia C CXX RC)

if(NOT PAWOS_SOURCE_DIR)
    get_filename_component(PAWOS_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../.. ABSOLUTE)
endif()
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
if(PAWOS_CCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER ccache)
    set(CMAKE_CXX_COMPILER_LAUNCHER ccache)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_CXX_STANDARD 23)
set(_3rd ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty)

### libraries PawOS has already

set(_z ${PAWOS_SOURCE_DIR}/sdk/lib/3rdparty/zlib)
add_library(zlib STATIC ${_z}/adler32.c ${_z}/compress.c ${_z}/crc32.c ${_z}/deflate.c ${_z}/inffast.c ${_z}/inflate.c
    ${_z}/inftrees.c ${_z}/trees.c ${_z}/uncompr.c ${_z}/zutil.c)
target_include_directories(zlib PUBLIC ${PAWOS_SOURCE_DIR}/sdk/include/reactos/libs/zlib)

set(_b ${PAWOS_SOURCE_DIR}/sdk/lib/3rdparty/bzip2)
add_library(bzip2 STATIC ${_b}/bzlib.c ${_b}/blocksort.c ${_b}/compress.c ${_b}/crctable.c ${_b}/decompress.c ${_b}/huffman.c
    ${_b}/randtable.c)
target_include_directories(bzip2 PUBLIC ${_b})

set(_j ${PAWOS_SOURCE_DIR}/dll/3rdparty/libjpeg)
file(GLOB _jpeg ${_j}/j*.c)
list(FILTER _jpeg EXCLUDE REGEX "jmem(ansi|dos|mac|name)|jpegtran")
add_library(jpeg STATIC ${_jpeg})
target_include_directories(jpeg PUBLIC ${PAWOS_SOURCE_DIR}/sdk/include/reactos/libs/libjpeg)

target_compile_definitions(jpeg PUBLIC JPEG_STATIC)

target_compile_options(zlib PRIVATE -w)
target_compile_options(bzip2 PRIVATE -w)
target_compile_options(jpeg PRIVATE -w)

### FFmpeg

set(_ff ${_3rd}/ffmpeg)
include(${_ff}/files.cmake)
list(TRANSFORM FFMPEG_SOURCE PREPEND ${_ff}/)
add_library(ffmpeg STATIC ${FFMPEG_SOURCE})
target_include_directories(ffmpeg PUBLIC ${_ff})
target_include_directories(ffmpeg PRIVATE ${_ff}/compat/stdbit)
target_compile_definitions(ffmpeg PRIVATE _ISOC11_SOURCE _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE WIN32_LEAN_AND_MEAN
    _POSIX_C_SOURCE=200112 _XOPEN_SOURCE=600 PIC ZLIB_CONST HAVE_AV_CONFIG_H _WIN32_WINNT=0x0601 __USE_MINGW_ANSI_STDIO=0)
target_compile_options(ffmpeg PRIVATE -std=c17 -U__STRICT_ANSI__ -fomit-frame-pointer -O3 -fno-math-errno -fno-signed-zeros -w)
target_link_libraries(ffmpeg PUBLIC zlib bcrypt)

# The hand-written fast parts need nasm. Without it everything still works, only slower
find_program(NASM nasm)
if(NASM)
    target_compile_definitions(ffmpeg PRIVATE PAWOS_HAS_NASM=1)
    foreach(_file ${FFMPEG_NASM})
        get_filename_component(_dir ${_file} DIRECTORY)
        string(REPLACE "/" "_" _object ${_file})
        set(_object ${CMAKE_CURRENT_BINARY_DIR}/nasm/${_object}.obj)
        add_custom_command(OUTPUT ${_object}
            COMMAND ${NASM} -f win64 -I${_ff}/ -I${_ff}/${_dir}/ -P${_ff}/config.asm -o ${_object} ${_ff}/${_file}
            DEPENDS ${_ff}/${_file} ${_ff}/config.asm)
        target_sources(ffmpeg PRIVATE ${_object})
        set_source_files_properties(${_object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    endforeach()
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/nasm)
else()
    message(WARNING "nasm not found: the player will need more of the processor for videos")
    target_compile_definitions(ffmpeg PRIVATE PAWOS_HAS_NASM=0)
endif()

### dav1d (AV1 videos): an optional extra, so nothing asks for it here. "ninja dav1d" makes dav1d.dll

set(_dv ${_3rd}/dav1d)
include(${_dv}/files.cmake)
list(TRANSFORM DAV1D_SOURCE PREPEND ${_dv}/)
list(TRANSFORM DAV1D_BITDEPTH_SOURCE PREPEND ${_dv}/)
add_library(dav1d SHARED EXCLUDE_FROM_ALL ${DAV1D_SOURCE})
set_target_properties(dav1d PROPERTIES PREFIX "")
target_compile_definitions(dav1d PRIVATE DAV1D_BUILDING_DLL)
target_link_options(dav1d PRIVATE -static -s)
foreach(_depth 8 16)
    add_library(dav1d${_depth} OBJECT EXCLUDE_FROM_ALL ${DAV1D_BITDEPTH_SOURCE})
    target_compile_definitions(dav1d${_depth} PRIVATE BITDEPTH=${_depth})
    target_sources(dav1d PRIVATE $<TARGET_OBJECTS:dav1d${_depth}>)
endforeach()
foreach(_target dav1d dav1d8 dav1d16)
    target_include_directories(${_target} PRIVATE ${_dv} ${_dv}/include ${_dv}/include/dav1d)
    target_compile_options(${_target} PRIVATE -std=c99 -O3 -fomit-frame-pointer -ffast-math -mcmodel=small -w)
    target_compile_definitions(${_target} PRIVATE PAWOS_HAS_NASM=$<BOOL:${NASM}>)
endforeach()
if(NASM)
    foreach(_file ${DAV1D_NASM})
        get_filename_component(_object ${_file} NAME_WE)
        set(_object ${CMAKE_CURRENT_BINARY_DIR}/nasm/dav1d_${_object}.obj)
        add_custom_command(OUTPUT ${_object}
            COMMAND ${NASM} -f win64 -O2 -I${_dv}/ -I${_dv}/src/ -o ${_object} ${_dv}/${_file}
            DEPENDS ${_dv}/${_file} ${_dv}/config.asm ${_dv}/src/ext/x86/x86inc.asm)
        target_sources(dav1d PRIVATE ${_object})
        set_source_files_properties(${_object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    endforeach()
endif()
# FFmpeg gets stand-ins that find the library when it is there
target_sources(ffmpeg PRIVATE av1.c)
target_include_directories(ffmpeg PRIVATE ${_dv}/include)

### libvpx (VP8 pictures in recordings). Its fast parts are not optional here, so without nasm there is no recorder

set(_vpx ${_3rd}/vpx)
if(NASM)
    include(${_vpx}/files.cmake)
    add_library(vpx STATIC)
    foreach(_file ${VPX_SOURCE})
        target_sources(vpx PRIVATE ${_vpx}/${_file})
        foreach(_kind sse2 sse3 ssse3 sse4 avx avx2 avx512)
            if(_file MATCHES "_${_kind}\\.c$")
                set(_flag -m${_kind})
                if(_kind STREQUAL "sse4")
                    set(_flag -msse4.1)
                elseif(_kind STREQUAL "avx512")
                    set(_flag "-mavx512f;-mavx512cd;-mavx512bw;-mavx512dq;-mavx512vl")
                endif()
                set_source_files_properties(${_vpx}/${_file} PROPERTIES COMPILE_OPTIONS "${_flag}")
            endif()
        endforeach()
    endforeach()
    target_include_directories(vpx PUBLIC ${_vpx})
    target_compile_options(vpx PRIVATE -std=gnu11 -O3 -w)
    foreach(_file ${VPX_NASM})
        get_filename_component(_object ${_file} NAME_WE)
        set(_object ${CMAKE_CURRENT_BINARY_DIR}/nasm/vpx_${_object}.obj)
        add_custom_command(OUTPUT ${_object}
            COMMAND ${NASM} -f win64 -I${_vpx}/ -o ${_object} ${_vpx}/${_file}
            DEPENDS ${_vpx}/${_file} ${_vpx}/vpx_config.asm)
        target_sources(vpx PRIVATE ${_object})
        set_source_files_properties(${_object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    endforeach()
endif()

### PDFium

set(_pdf ${_3rd}/pdfium)
set(_t ${_pdf}/third_party)
include(${_pdf}/files.cmake)
list(TRANSFORM PDFIUM_SOURCE PREPEND ${_pdf}/)
add_library(pdfium STATIC ${PDFIUM_SOURCE} ${_3rd}/pdfium_ends.cpp)
target_include_directories(pdfium PUBLIC ${_pdf}/public)
target_include_directories(pdfium PRIVATE ${_pdf} ${_t}/abseil-cpp ${_t}/freetype/include ${_t}/freetype/src/include
    ${_t}/libopenjpeg ${_t}/icu/source/common ${_t}/highway/src ${_t}/fast_float/src/include ${_t}/dragonbox/src/include
    ${_t}/lcms/src/include)
target_compile_definitions(pdfium PRIVATE WIN32_LEAN_AND_MEAN PDF_USE_AGG PDF_ENABLE_FREETYPE OPJ_STATIC FPDF_IMPLEMENTATION
    HWY_COMPILE_ONLY_STATIC U_STATIC_IMPLEMENTATION U_COMMON_IMPLEMENTATION FT2_BUILD_LIBRARY NOMINMAX UNICODE _UNICODE
    _WIN32_WINNT=0x0601 _USE_MATH_DEFINES "FT_CONFIG_MODULES_H=\"freetype-custom-config/ftmodule.h\""
    "FT_CONFIG_OPTIONS_H=\"freetype-custom-config/ftoption.h\"")
target_compile_options(pdfium PRIVATE -w -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
target_link_libraries(pdfium PRIVATE zlib jpeg)
# asks at run time whether a Windows 8 function is there
set_source_files_properties(${_pdf}/core/fxcrt/win/win_util.cc PROPERTIES COMPILE_OPTIONS "-U_WIN32_WINNT;-D_WIN32_WINNT=0x0602")

### the programs

# A test build can fetch the H.264 decoder from another place: -DTEST_CISCO_URL=http://... -DTEST_CISCO_HASH=sha256
function(add_program _name)
    add_executable(${_name} WIN32 ${ARGN} draw.cpp)
    target_include_directories(${_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(${_name} PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0601 WINVER=0x0601)
    target_compile_options(${_name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wno-missing-field-initializers -ffunction-sections -fdata-sections>)
    target_link_options(${_name} PRIVATE -municode -static -Wl,--gc-sections -s)
endfunction()

add_program(pawplay player.cpp engine.cpp h264.cpp cisco.cpp player.rc)
target_include_directories(pawplay PRIVATE ${_3rd}/openh264)
target_link_libraries(pawplay PRIVATE ffmpeg bzip2 comctl32 comdlg32 shlwapi shell32 ole32 winmm wininet gdi32 user32 advapi32)
if(TEST_CISCO_URL)
    target_compile_definitions(pawplay PRIVATE "CISCO_URL=L\"${TEST_CISCO_URL}\"" "CISCO_HASH=\"${TEST_CISCO_HASH}\"")
endif()

add_program(pawlive live.cpp scenes.cpp h264.cpp cisco.cpp live.rc)
target_include_directories(pawlive PRIVATE ${_3rd}/openh264)
target_link_libraries(pawlive PRIVATE ffmpeg bzip2 gdiplus comctl32 shlwapi shell32 ole32 winmm wininet gdi32 user32 advapi32)

if(NASM)
    add_program(pawsnap snap.cpp panel.cpp pick.cpp draw_on.cpp record.cpp encode.cpp sound.cpp cisco.cpp snap.rc)
    target_include_directories(pawsnap PRIVATE ${_3rd}/openh264)
    target_link_libraries(pawsnap PRIVATE ffmpeg vpx winpthread bzip2 gdiplus uxtheme comctl32 comdlg32 shlwapi shell32 ole32 uuid winmm wininet gdi32 user32 advapi32)
    if(TEST_CISCO_URL)
        target_compile_definitions(pawsnap PRIVATE "CISCO_URL=L\"${TEST_CISCO_URL}\"" "CISCO_HASH=\"${TEST_CISCO_HASH}\"")
    endif()
endif()

add_program(pawread reader.cpp reader.rc)
target_link_libraries(pawread PRIVATE pdfium comctl32 comdlg32 shlwapi shell32 ole32 msimg32 winspool gdi32 user32 advapi32)
if(PAWOS_MAP)
    target_link_options(pawread PRIVATE -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/pawread.map)
endif()

# AAC sound for all programs that ask Media Foundation, under the name and number they expect
add_library(msauddecmft MODULE aacmft.cpp aacmft.def)
set_target_properties(msauddecmft PROPERTIES PREFIX "")
target_compile_definitions(msauddecmft PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(msauddecmft PRIVATE -Wall -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections)
target_link_options(msauddecmft PRIVATE -static -Wl,--gc-sections -s)
target_link_libraries(msauddecmft PRIVATE ffmpeg mfplat mfuuid ole32 shell32)

set_source_files_properties(player.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h;${CMAKE_CURRENT_SOURCE_DIR}/player.ico;${CMAKE_CURRENT_SOURCE_DIR}/cisco-licence.txt")
set_source_files_properties(reader.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lang/en-US.rc;${CMAKE_CURRENT_SOURCE_DIR}/resource.h;${CMAKE_CURRENT_SOURCE_DIR}/reader.ico")
