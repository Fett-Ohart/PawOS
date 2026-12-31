
# The driver graft: Linux drivers, unchanged, on a thin layer of our own. See README.md.

if(NOT ARCH STREQUAL "amd64" OR MSVC)
    return()
endif()

option(GRAFT_DEBUGCON "Copy the grafted drivers' messages to QEMU's debug port" OFF)
option(GRAFT_SELFTEST "Start and stop each grafted card 20 times and run Linux's own card test at boot" OFF)
set(GRAFT_LINUX ${CMAKE_CURRENT_SOURCE_DIR}/linux-6.12.124)

# add_grafted_net_driver(<name> DESCRIPTION <text> INF <file> RC <file> LINUX <files under linux-6.12.124>)
function(add_grafted_net_driver _name)
    cmake_parse_arguments(_G "" "DESCRIPTION;INF;RC" "LINUX" ${ARGN})

    # The Linux side: Linux's names and types, no NT headers. Bit fields must be laid out
    # the way Linux's compiler does it, because the hardware reads them.
    list(TRANSFORM _G_LINUX PREPEND ${GRAFT_LINUX}/)
    add_library(${_name}_linux OBJECT ${_G_LINUX} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/core/linuxkpi.c)
    target_include_directories(${_name}_linux BEFORE PRIVATE
        ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include
        ${GRAFT_LINUX}/include
        ${GRAFT_LINUX}/include/uapi)
    target_include_directories(${_name}_linux PRIVATE ${GRAFT_LINUX}/include/uapi ${GRAFT_LINUX}/include)
    target_compile_definitions(${_name}_linux PRIVATE __KERNEL__ KBUILD_MODNAME="${_name}")
    target_compile_options(${_name}_linux PRIVATE
        -std=gnu11 -ffreestanding -fno-builtin -mno-ms-bitfields -mno-sse -mno-mmx -mno-80387
        -fno-delete-null-pointer-checks -fwrapv -Wno-pointer-sign -Wno-sign-compare -Wno-pointer-arith
        -Werror=implicit-function-declaration -Werror=incompatible-pointer-types)

    # The NT side
    add_library(${_name} MODULE
        ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/core/host_nt.c
        ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ndis/ndis_glue.c
        $<TARGET_OBJECTS:${_name}_linux>
        ${_G_RC})
    target_include_directories(${_name} PRIVATE ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include)
    target_compile_definitions(${_name} PRIVATE
        NDIS50_MINIPORT NDIS_MINIPORT_DRIVER NDIS_LEGACY_MINIPORT=1 GRAFT_DESCRIPTION="${_G_DESCRIPTION}")
    if(GRAFT_SELFTEST)
        target_compile_definitions(${_name} PRIVATE GRAFT_SELFTEST)
    endif()
    if(GRAFT_DEBUGCON)
        target_compile_definitions(${_name} PRIVATE GRAFT_DEBUGCON)
    endif()
    set_module_type(${_name} kernelmodedriver)
    add_importlibs(${_name} ndis ntoskrnl hal)
    add_cd_file(TARGET ${_name} DESTINATION reactos/system32/drivers FOR all)
    add_driver_inf(${_name} ${_G_INF})
endfunction()

add_subdirectory(e100)
