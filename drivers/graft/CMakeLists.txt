
# The driver graft: Linux drivers, unchanged, on a thin layer of our own. See README.md.

if(NOT ARCH STREQUAL "amd64" OR MSVC)
    return()
endif()

if(POLICY CMP0116)
    cmake_policy(SET CMP0116 NEW)
endif()

# Linux code is compiled by a Linux compiler, because it expects 64-bit "long"s and Linux's way of
# passing parameters. tools/elf2coff.py turns the result into an object file our linker takes.
find_program(GRAFT_LINUX_CC NAMES x86_64-linux-gnu-gcc gcc PATHS /usr/bin NO_DEFAULT_PATH)
find_program(GRAFT_LINUX_LD NAMES x86_64-linux-gnu-ld ld PATHS /usr/bin NO_DEFAULT_PATH)
find_program(GRAFT_PYTHON NAMES python3 python)
if(NOT GRAFT_LINUX_CC OR NOT GRAFT_LINUX_LD OR NOT GRAFT_PYTHON)
    message(WARNING "Driver graft left out: it needs Linux's own gcc and ld in /usr/bin, and Python 3")
    return()
endif()

option(GRAFT_DEBUGCON "Copy the grafted drivers' messages to QEMU's debug port" OFF)
option(GRAFT_SELFTEST "Start and stop each grafted card 20 times and run Linux's own card test at boot" OFF)
option(GRAFT_BOCHS "Let Linux's driver run the Bochs/QEMU graphics card instead of ReactOS's bochsmp" OFF)
option(GRAFT_ALL_ON "For a test stick: also start the network drivers that never met a real chip (CAREFUL) by themselves, each with a log in PawOS's folder" OFF)
set(GRAFT_AMD "" CACHE FILEPATH "AMD's driver, built by tools/new-linux.py join. Empty: leave it out")
set(GRAFT_NVIDIA "" CACHE FILEPATH "Nouveau, for NVIDIA cards, built by tools/new-linux.py join. Empty: leave it out")
set(GRAFT_XE "" CACHE FILEPATH "xe, for Intel's newest graphics chips, built by tools/new-linux.py join. Empty: leave it out")
set(GRAFT_I915 "" CACHE FILEPATH "i915, for Intel graphics chips up to about 2024, built by tools/new-linux.py join. Empty: leave it out")
set(GRAFT_LINUX ${CMAKE_CURRENT_SOURCE_DIR}/linux) # which version: see linux/VERSION, and tools/new-linux.py
set(GRAFT_DIR ${CMAKE_CURRENT_SOURCE_DIR})

# No SSE/x87 (kernel), no red zone (NT interrupts use the same stack), position independent and
# everything hidden (plain relative addresses only, no GOT).
set(GRAFT_LINUX_FLAGS
    -std=gnu11 -O2 -fPIE -ffreestanding -fno-builtin -fno-common -fno-strict-aliasing -fwrapv
    -fno-delete-null-pointer-checks -fno-stack-protector -fno-asynchronous-unwind-tables
    -fno-jump-tables -fcf-protection=none -fvisibility=hidden -mno-red-zone
    -mno-sse -mno-mmx -mno-80387 -mcmodel=small
    -include ${GRAFT_DIR}/include/graft/hidden.h
    -Wall -Wno-pointer-sign -Wno-sign-compare -Wno-pointer-arith
    -Werror=implicit-function-declaration -Werror=incompatible-pointer-types)

# graft_linux_object(<name> <KBUILD_MODNAME> <sources>...) builds <name>.obj, sets <name>_OBJ
function(graft_linux_object _name _modname)
    set(_objs)
    foreach(_src ${ARGN})
        file(RELATIVE_PATH _rel ${GRAFT_DIR} ${_src})
        string(REPLACE "/" "_" _rel ${_rel})
        set(_o ${CMAKE_CURRENT_BINARY_DIR}/${_name}.dir/${_rel}.o)
        add_custom_command(OUTPUT ${_o}
            COMMAND ${GRAFT_LINUX_CC} ${GRAFT_LINUX_FLAGS}
                -I${GRAFT_DIR}/include -I${GRAFT_LINUX}/include/uapi -I${GRAFT_LINUX}/include
                -D__KERNEL__ -DKBUILD_MODNAME=\"${_modname}\"
                -MD -MF ${_o}.d -MT ${_o} -c ${_src} -o ${_o}
            DEPENDS ${_src} DEPFILE ${_o}.d
            COMMENT "Building Linux object ${_rel}" VERBATIM)
        list(APPEND _objs ${_o})
    endforeach()
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_name}.dir)
    set(_obj ${CMAKE_CURRENT_BINARY_DIR}/${_name}.obj)
    add_custom_command(OUTPUT ${_obj}
        COMMAND ${GRAFT_LINUX_LD} -r -o ${_name}.dir/all.o ${_objs}
        COMMAND ${GRAFT_PYTHON} ${GRAFT_DIR}/tools/elf2coff.py --border host_ --entry kpi_
            ${_name}.dir/all.o ${_obj}
        DEPENDS ${_objs} ${GRAFT_DIR}/tools/elf2coff.py
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        COMMENT "Converting ${_name}.obj" VERBATIM)
    set_source_files_properties(${_obj} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    set(${_name}_OBJ ${_obj} PARENT_SCOPE)
endfunction()

# add_grafted_net_driver(<name> DESCRIPTION <text> INF <file> RC <file> LINUX <files under linux>)
function(add_grafted_net_driver _name)
    cmake_parse_arguments(_G "" "DESCRIPTION;INF;RC" "LINUX" ${ARGN})

    # The Linux side: Linux's names and types, no NT headers.
    list(TRANSFORM _G_LINUX PREPEND ${GRAFT_LINUX}/)
    graft_linux_object(${_name}_linux ${_name} ${_G_LINUX} ${GRAFT_DIR}/core/linuxkpi.c)

    # The NT side
    add_library(${_name} MODULE
        ${GRAFT_DIR}/core/host_nt.c
        ${GRAFT_DIR}/ndis/ndis_glue.c
        ${${_name}_linux_OBJ}
        ${_G_RC})
    target_include_directories(${_name} PRIVATE ${GRAFT_DIR}/include)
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

# The newer way, for drivers too big for our own short headers: Linux's real headers, our kernel/include
# in front of them for everything that touches the processor, and Linux's own library code.
set(GRAFT_KERNEL_FLAGS ${GRAFT_LINUX_FLAGS})
list(FILTER GRAFT_KERNEL_FLAGS EXCLUDE REGEX "^(-include|.*/hidden[.]h)$")
list(APPEND GRAFT_KERNEL_FLAGS
    -nostdinc -fshort-wchar -fms-extensions
    -Wno-address-of-packed-member -Wno-format-overflow -Wno-format-truncation -Wno-unused -Wno-missing-braces -Wno-override-init -Werror=int-conversion
    -I${GRAFT_DIR}/kernel/include
    -I${GRAFT_LINUX}/arch/x86/include
    -I${GRAFT_DIR}/kernel/generated/arch/generated
    -I${GRAFT_LINUX}/include
    -I${GRAFT_LINUX}/arch/x86/include/uapi
    -I${GRAFT_DIR}/kernel/generated/arch/generated/uapi
    -I${GRAFT_LINUX}/include/uapi
    -I${GRAFT_DIR}/kernel/generated/include
    -I${GRAFT_LINUX}
    -idirafter ${GRAFT_DIR}/include
    -include ${GRAFT_LINUX}/include/linux/compiler-version.h
    -include ${GRAFT_DIR}/kernel/include/graft/kconfig.h
    -include ${GRAFT_LINUX}/include/linux/compiler_types.h
    -include ${GRAFT_DIR}/include/graft/hidden.h
    -D__KERNEL__)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${GRAFT_DIR}/kernel/files.txt)
set(GRAFT_KERNEL_OWN acpi sched mm device bus pci irq extras misc waiting drm door missing)

# graft_kernel_object(<name> [FAMILY <family>...] [FOLDERS <Linux folders with headers>...] SOURCES <sources>...) builds <name>_linux.obj from these, Linux's core and kernel/, sets <name>_OBJ.
# A family (kernel/families/) brings its own Linux settings, more of Linux's files and more translator, and can leave common files out.
# With several families the first one's settings count. Without a family SOURCES may be left away.
function(graft_kernel_object _name)
    cmake_parse_arguments(_K "" "" "FAMILY;FOLDERS;SOURCES" ${ARGN})
    file(STRINGS ${GRAFT_DIR}/kernel/files.txt _files REGEX "^[^#]")
    list(TRANSFORM _files PREPEND ${GRAFT_LINUX}/)
    foreach(_own ${GRAFT_KERNEL_OWN})
        list(APPEND _files ${GRAFT_DIR}/kernel/${_own}.c)
    endforeach()
    set(_family_flags)
    foreach(_f ${_K_FAMILY})
        set(_family ${GRAFT_DIR}/kernel/families/${_f})
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_family}/files.txt)
        file(STRINGS ${_family}/files.txt _more REGEX "^[^#]")
        foreach(_line ${_more})
            if(_line MATCHES "^without OWN/(.*)")
                list(REMOVE_ITEM _files ${GRAFT_DIR}/kernel/${CMAKE_MATCH_1})
            elseif(_line MATCHES "^without (.*)")
                list(FILTER _files EXCLUDE REGEX "^${GRAFT_LINUX}/${CMAKE_MATCH_1}")
            else()
                list(APPEND _files ${GRAFT_LINUX}/${_line})
            endif()
        endforeach()
        file(GLOB _more CONFIGURE_DEPENDS ${_family}/*.c)
        list(APPEND _files ${_more})
        list(APPEND _family_flags -I${_family}/include)
    endforeach()
    foreach(_f ${_K_FOLDERS})
        list(APPEND _family_flags -I${GRAFT_LINUX}/${_f})
    endforeach()
    list(APPEND _files ${_K_SOURCES} ${_K_UNPARSED_ARGUMENTS})
    list(REMOVE_DUPLICATES _files)

    set(_dir ${CMAKE_CURRENT_BINARY_DIR}/${_name}_linux.dir)
    file(MAKE_DIRECTORY ${_dir})
    set(_objs)
    foreach(_src ${_files})
        file(RELATIVE_PATH _rel ${GRAFT_DIR} ${_src})
        string(REPLACE "/" "_" _rel ${_rel})
        get_filename_component(_mod ${_src} NAME_WE)
        string(REPLACE "-" "_" _mod ${_mod})
        get_filename_component(_srcdir ${_src} DIRECTORY)
        set(_o ${_dir}/${_rel}.o)
        add_custom_command(OUTPUT ${_o}
            COMMAND ${GRAFT_LINUX_CC} ${_family_flags} ${GRAFT_KERNEL_FLAGS} -I${_srcdir}
                -DGRAFT_FILE_${_mod} -DKBUILD_MODNAME=\"${_mod}\" -DKBUILD_BASENAME=\"${_mod}\" -DKBUILD_MODFILE=\"${_mod}\"
                -D__KBUILD_MODNAME=kmod_${_mod}
                -MD -MF ${_o}.d -MT ${_o} -c ${_src} -o ${_o}
            DEPENDS ${_src} DEPFILE ${_o}.d
            COMMENT "Building Linux object ${_rel}" VERBATIM)
        list(APPEND _objs ${_o})
    endforeach()
    set(_obj ${CMAKE_CURRENT_BINARY_DIR}/${_name}_linux.obj)
    add_custom_command(OUTPUT ${_obj}
        COMMAND ${GRAFT_LINUX_LD} -r -T ${GRAFT_DIR}/kernel/linux.lds -o ${_dir}/all.o ${_objs}
        COMMAND ${GRAFT_PYTHON} ${GRAFT_DIR}/tools/elf2coff.py --border host_ --entry kpi_ ${_dir}/all.o ${_obj}
        DEPENDS ${_objs} ${GRAFT_DIR}/kernel/linux.lds ${GRAFT_DIR}/tools/elf2coff.py
        COMMENT "Converting ${_name}_linux.obj" VERBATIM)
    set_source_files_properties(${_obj} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    set(${_name}_OBJ ${_obj} PARENT_SCOPE)
endfunction()

# The NT side: core/host_nt.c plus one glue file. With GRAFT_NO_DOOR set, programs can't open the card themselves
function(add_grafted_driver _name _glue _obj _rc _description)
    # NT's miniport headers and its kernel headers don't mix, so the host side is a library of its own
    if(GRAFT_NO_DOOR)
        set(_door ${GRAFT_DIR}/door/nodoor_nt.c)
    else()
        set(_door ${GRAFT_DIR}/door/door_nt.c)
    endif()
    add_library(${_name}_host OBJECT ${GRAFT_DIR}/core/host_nt.c ${GRAFT_DIR}/core/message_irq.c ${GRAFT_DIR}/core/interrupt_nt.c ${GRAFT_DIR}/core/guard_nt.c ${_door})
    target_include_directories(${_name}_host PRIVATE ${GRAFT_DIR}/include)
    target_compile_definitions(${_name}_host PRIVATE GRAFT_KERNEL)
    target_link_libraries(${_name}_host PRIVATE ${PSEH_LIB}) # brings the compiler's helper for _SEH2_TRY; without it the "catch" is silently left out
    if(GRAFT_DEBUGCON)
        target_compile_definitions(${_name}_host PRIVATE GRAFT_DEBUGCON)
    endif()
    if(GRAFT_ALL_ON)
        target_compile_definitions(${_name}_host PRIVATE GRAFT_ALL_ON)
    endif()
    add_dependencies(${_name}_host psdk xdk)

    add_library(${_name} MODULE ${GRAFT_DIR}/${_glue} $<TARGET_OBJECTS:${_name}_host> ${_obj} ${_rc})
    target_include_directories(${_name} PRIVATE ${GRAFT_DIR}/include)
    target_compile_definitions(${_name} PRIVATE GRAFT_DESCRIPTION="${_description}")
    target_link_libraries(${_name} ${PSEH_LIB})
    set_module_type(${_name} kernelmodedriver)
    add_importlibs(${_name} ${ARGN} ntoskrnl hal)
endfunction()

# add_grafted_video_driver(<name> DESCRIPTION <text> RC <file> LINUX <files under linux>)
function(add_grafted_video_driver _name)
    cmake_parse_arguments(_G "" "DESCRIPTION;RC" "LINUX" ${ARGN})
    list(TRANSFORM _G_LINUX PREPEND ${GRAFT_LINUX}/)
    graft_kernel_object(${_name} ${_G_LINUX})
    add_grafted_driver(${_name} video/video_glue.c ${${_name}_OBJ} ${_G_RC} "${_G_DESCRIPTION}" videoprt)
endfunction()

# add_grafted_usb_driver(<name> <object from graft_kernel_object(... FAMILY usb ...)> <rc> <description>)
function(add_grafted_usb_driver _name _obj _rc _description)
    set(GRAFT_NO_DOOR ON)
    add_grafted_driver(${_name} usb/usb_glue.c ${_obj} ${_rc} "${_description}" usbd)
endfunction()

# add_grafted_network_driver(<name> DESCRIPTION <text> RC <file> INF <file> FAMILY <families> LINUX <files under linux> [OPTIONS <Linux module options>] [CAREFUL | PROVEN])
# OPTIONS: how it starts, "name=value name=value". Dependable beats fast here. The registry value Options comes after them.
# CAREFUL: for a chip that no test has ever met. On a live disc or stick it stays off until tests/start-wifi.c starts it by hand, or GRAFT_ALL_ON is set.
# PROVEN: a Wi-Fi driver that has worked on a real chip. It starts by itself everywhere, the others stay careful.
# Every driver is guarded: if the PC stops while it starts, it stays off at the next start (core/guard_nt.c).
function(add_grafted_network_driver _name)
    cmake_parse_arguments(_G "CAREFUL;PROVEN" "DESCRIPTION;RC;INF;OPTIONS" "FAMILY;FOLDERS;LINUX;SOURCES" ${ARGN})
    list(TRANSFORM _G_LINUX PREPEND ${GRAFT_LINUX}/)
    graft_kernel_object(${_name} FAMILY ${_G_FAMILY} FOLDERS ${_G_FOLDERS} SOURCES ${_G_LINUX} ${_G_SOURCES})
    set(GRAFT_NO_DOOR ON)
    add_grafted_driver(${_name} ndis/ndis_glue.c ${${_name}_OBJ} ${_G_RC} "${_G_DESCRIPTION}" ndis)
    target_compile_definitions(${_name} PRIVATE GRAFT_KERNEL NDIS50_MINIPORT NDIS_MINIPORT_DRIVER NDIS_LEGACY_MINIPORT=1)
    if(GRAFT_SELFTEST)
        target_compile_definitions(${_name} PRIVATE GRAFT_SELFTEST)
    endif()
    if(usb-net IN_LIST _G_FAMILY)
        target_sources(${_name}_host PRIVATE ${GRAFT_DIR}/usb/usb_glue.c)
        target_compile_definitions(${_name}_host PRIVATE GRAFT_USB_NET)
        target_compile_definitions(${_name} PRIVATE GRAFT_USB_NET)
        add_importlibs(${_name} usbd)
    endif()
    if(wifi IN_LIST _G_FAMILY)
        target_sources(${_name} PRIVATE ${GRAFT_DIR}/ndis/wifi_door.c)
        target_sources(${_name}_host PRIVATE ${GRAFT_DIR}/ndis/wifi_known.c)
        target_compile_definitions(${_name} PRIVATE GRAFT_WIFI)
        set(_G_CAREFUL ON)
    endif()
    if(_G_CAREFUL AND NOT _G_PROVEN AND NOT GRAFT_ALL_ON)
        target_compile_definitions(${_name} PRIVATE GRAFT_CAREFUL)
    endif()
    if(_G_OPTIONS)
        target_compile_definitions(${_name} PRIVATE "GRAFT_OPTIONS=\"${_G_OPTIONS} \"")
    endif()
    if(_G_INF) # without one: test drivers
        add_cd_file(TARGET ${_name} DESTINATION reactos/system32/drivers FOR all)
        add_driver_inf(${_name} ${_G_INF})
    else()
        set_target_properties(${_name} ${_name}_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endfunction()
macro(add_grafted_wifi_driver) # until NT's own Wi-Fi knows the card it looks like a wired one, see kernel/families/wifi/join.c
    add_grafted_network_driver(${ARGV})
endmacro()

add_subdirectory(e100)
add_subdirectory(e1000e)
add_subdirectory(igb)
add_subdirectory(igc)
add_subdirectory(r8169)
add_subdirectory(rtw88)
add_subdirectory(rtw89)
add_subdirectory(iwlwifi)
add_subdirectory(mt76)
add_subdirectory(ath9k)
add_subdirectory(ath10k)
add_subdirectory(ath11k)
add_subdirectory(ath12k)
add_subdirectory(rtw88u)
add_subdirectory(rtw89u)
add_subdirectory(rtl8xxxu)
add_subdirectory(mt76u)
add_subdirectory(mt7601u)
add_subdirectory(rt2800u)
add_subdirectory(ath9ku)
add_subdirectory(usbnet)
add_subdirectory(brcmfmac)
add_subdirectory(brcmfmacu)
add_subdirectory(brcmsmac)
add_subdirectory(firmware)
add_subdirectory(pretend)
add_subdirectory(bochs)
add_subdirectory(edu)
add_subdirectory(vgem)
add_subdirectory(vram)
add_subdirectory(virtio)
add_subdirectory(qxl)
add_subdirectory(watch)
add_subdirectory(amdgpu)
add_subdirectory(bt)
add_subdirectory(btusb)
add_subdirectory(xpad)
add_subdirectory(lxuvc)
add_subdirectory(nouveau)
add_subdirectory(xe)
add_subdirectory(i915)
