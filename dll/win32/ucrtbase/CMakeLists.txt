
spec2def(ucrtbase.dll ucrtbase.spec NO_DBG ADD_IMPORTLIB)

# Hack to replace the old CRT include directory with the UCRT include directory
get_property(INCLUDE_DIRS DIRECTORY . PROPERTY INCLUDE_DIRECTORIES)
list(REMOVE_ITEM INCLUDE_DIRS "${REACTOS_SOURCE_DIR}/sdk/include/crt")
set_property(DIRECTORY . PROPERTY INCLUDE_DIRECTORIES ${INCLUDE_DIRS})
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/ucrt)

add_compile_definitions(
    _UCRT
    _CORECRT_BUILD
    CRTDLL
)

# Math that Microsoft's sources come without: musl's, MIT licence
list(APPEND MUSL_SOURCE
    musl/__cos.c
    musl/__cosdf.c
    musl/__sin.c
    musl/__sindf.c
    musl/acosh.c
    musl/acoshf.c
    musl/asinh.c
    musl/asinhf.c
    musl/atanh.c
    musl/atanhf.c
    musl/cbrt.c
    musl/cbrtf.c
    musl/erf.c
    musl/erff.c
    musl/expm1.c
    musl/expm1f.c
    musl/fdim.c
    musl/fdimf.c
    musl/ilogb.c
    musl/ilogbf.c
    musl/lgamma_r.c
    musl/lgammaf_r.c
    musl/llrint.c
    musl/llrintf.c
    musl/llround.c
    musl/llroundf.c
    musl/log1p.c
    musl/log1pf.c
    musl/logb.c
    musl/logbf.c
    musl/lround.c
    musl/lroundf.c
    musl/modff.c
    musl/nearbyint.c
    musl/nearbyintf.c
    musl/remainder.c
    musl/remainderf.c
    musl/remquo.c
    musl/remquof.c
    musl/rint.c
    musl/rintf.c
    musl/tgamma.c
    musl/tgammaf.c)
if(NOT MSVC)
    set_source_files_properties(${MUSL_SOURCE} c99math.c PROPERTIES COMPILE_OPTIONS "-fno-builtin;-Wno-unknown-pragmas;-Wno-maybe-uninitialized;-Wno-parentheses")
endif()

add_library(ucrtbase SHARED
    ${MUSL_SOURCE}
    c99math.c
    cxxguard.cpp
    printf.c
    stubs.c
    ucrtbase_stubs.c
    ucrtbase.def
)

if(NOT MSVC)
    target_compile_options(ucrtbase PRIVATE -Wno-builtin-declaration-mismatch)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    # Silence warnings in ucrtbase_stubs.c
    target_compile_options(ucrtbase PRIVATE -Wno-incompatible-library-redeclaration)
    target_compile_options(ucrtbase PRIVATE
        -fno-builtin-_lrotl
        -fno-builtin-_lrotr
        -fno-builtin-_rotl
        -fno-builtin-_rotr
        -fno-builtin-_rotl64
        -fno-builtin-_rotr64)
endif()

set_entrypoint(ucrtbase __acrt_DllMain 12)

target_link_libraries(ucrtbase
    ucrt
    msvcrt_shared
    crtmath
    vcruntime
    vcstartup
    chkstk
    wine
)

# Implicitly link to vcstartup
target_link_libraries(libucrtbase INTERFACE vcstartup)

# On x86, Clang emits calls to ceilf/floorf/sqrtf that ucrtbase.dll does not
# export there - see sdk/lib/crt/ucrtex.cmake. Spelled as the same condition
# rather than if(TARGET ucrtex) because dll/ is configured before sdk/lib/,
# so the target does not exist yet here (link targets resolve at generate
# time, so the forward reference is fine).
if(ARCH STREQUAL "i386" AND CMAKE_C_COMPILER_ID STREQUAL "Clang" AND NOT MSVC)
    target_link_libraries(libucrtbase INTERFACE ucrtex)
endif()

if(MSVC)
    target_link_libraries(ucrtbase runtmchk)
endif()

add_importlibs(ucrtbase kernel32 ntdll)

add_cd_file(TARGET ucrtbase DESTINATION reactos/system32 FOR all)
