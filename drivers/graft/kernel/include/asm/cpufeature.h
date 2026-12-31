/* No self-patching code: every question about the processor is answered from the table */
#include_next <asm/cpufeature.h>
#undef static_cpu_has
#define static_cpu_has(bit) boot_cpu_has(bit)
