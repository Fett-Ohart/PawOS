
# Player, Reader and Pawparazzi are ordinary 64-bit programs. Their engines (FFmpeg, PDFium) need the compiler's own Windows headers
# and a modern C++ library, so they are built as a project of their own (programs/CMakeLists.txt) with the same compiler.
# Compilers that can't do that leave them out: the old media player then keeps the songs, see boot/bootdata/CMakeLists.txt.
if(NOT PAWOS_MEDIA)
    return()
endif()

include(ExternalProject)

set(_media_programs pawplay pawlive pawread)
find_program(NASM nasm)
if(NASM)
    list(APPEND _media_programs pawsnap)    # without its fast code it couldn't keep up with the screen
endif()

set(_media_bin ${CMAKE_CURRENT_BINARY_DIR}/programs)
list(TRANSFORM _media_programs PREPEND ${_media_bin}/ OUTPUT_VARIABLE _media_exes)
list(TRANSFORM _media_exes APPEND .exe)
ExternalProject_Add(pawmedia
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/programs
    BINARY_DIR ${_media_bin}
    CMAKE_ARGS
        -DCMAKE_SYSTEM_NAME=Windows
        -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
        -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
        -DCMAKE_RC_COMPILER=${CMAKE_RC_COMPILER}
        -DCMAKE_BUILD_TYPE=Release
        -DPAWOS_SOURCE_DIR=${REACTOS_SOURCE_DIR}
        -DPAWOS_CCACHE=${ENABLE_CCACHE}
    BUILD_ALWAYS TRUE
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${_media_exes} ${_media_bin}/msauddecmft.dll)

foreach(_program ${_media_programs})
    add_cd_file(FILE ${_media_bin}/${_program}.exe TARGET pawmedia DESTINATION reactos/system32 FOR all)
endforeach()
add_cd_file(FILE ${_media_bin}/msauddecmft.dll TARGET pawmedia DESTINATION reactos/system32 FOR all)
