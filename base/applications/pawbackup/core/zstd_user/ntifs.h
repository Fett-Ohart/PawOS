/* The Btrfs driver's copy of Zstandard asks the kernel for memory in two places. Here it gets it from malloc. */
#pragma once
#include <stdlib.h>
#define ExAllocatePoolWithTag(pool, size, tag) malloc(size)
#define ExFreePool(memory) free(memory)
