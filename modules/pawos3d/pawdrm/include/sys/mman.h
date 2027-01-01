/* pawdrm: just enough of mmap for a graphics driver. Offsets are 64 bits, whatever off_t is */
#pragma once
#include <stddef.h>
#include <stdint.h>
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_FAILED ((void *)-1)
#ifdef __cplusplus
extern "C" {
#endif
void *pawdrm_mmap(void *address, size_t length, int protection, int flags, int fd, uint64_t offset);
int pawdrm_munmap(void *address, size_t length);
#ifdef __cplusplus
}
#endif
/* with brackets, because Mesa also has members of that name */
#define mmap(...) pawdrm_mmap(__VA_ARGS__)
#define mmap64(...) pawdrm_mmap(__VA_ARGS__)
#define munmap(...) pawdrm_munmap(__VA_ARGS__)
