
# The Shield needs a 64-bit processor, and GCC or Clang (inline assembly)
if(ARCH STREQUAL "amd64" AND NOT MSVC)
    add_library(pawshield MODULE shield.c asm.S pawshield.rc)
    set_source_files_properties(svm.c vmx.c PROPERTIES HEADER_FILE_ONLY TRUE)
    # No floating point registers (they belong to whatever PawOS was doing), and no hidden calls to memset or memcpy
    target_compile_options(pawshield PRIVATE $<$<COMPILE_LANGUAGE:C>:-mgeneral-regs-only -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-stack-protector -O2>)
    set_module_type(pawshield kernelmodedriver)
    add_importlibs(pawshield ntoskrnl hal)
    add_cd_file(TARGET pawshield DESTINATION reactos/system32/drivers FOR all)
    add_registry_inf(pawshield_reg.inf)
endif()
