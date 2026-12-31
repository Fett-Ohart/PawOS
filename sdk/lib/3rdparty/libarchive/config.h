/* PawOS: hand written settings for libarchive, reading archives only. */
#pragma once
#define __LIBARCHIVE_CONFIG_H_INCLUDED 1
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_LIMITS_H 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_TIME_H 1
#define HAVE_WCHAR_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_SYS_UTIME_H 1
#define HAVE_EILSEQ 1
#define HAVE_WCSLEN 1
#define HAVE_WMEMCMP 1
#define HAVE_WMEMCPY 1
#define HAVE_WMEMMOVE 1
#define HAVE_WCTOMB 1
#define HAVE_DECL_SIZE_MAX 1
#define HAVE_DECL_INT32_MAX 1
#define HAVE_DECL_INT32_MIN 1
#define HAVE_DECL_INT64_MAX 1
#define HAVE_DECL_INT64_MIN 1
#define HAVE_DECL_UINT32_MAX 1
#define HAVE_DECL_UINT64_MAX 1
#define HAVE_DECL_INTMAX_MAX 1
#define HAVE_DECL_INTMAX_MIN 1
#define HAVE_DECL_UINTMAX_MAX 1
#define SIZEOF_SHORT 2
#define SIZEOF_INT 4
#define SIZEOF_LONG 4
#define SIZEOF_LONG_LONG 8
#define SIZEOF_WCHAR_T 2
#ifndef __GNUC__
#include <sys/types.h> /* ssize_t */
#endif

/* Our C library only has the _s versions when it is built for 0x600 and up: pawos_compat.c has them always */
#include <io.h>
#include <errno.h>
errno_t __cdecl pawos_sopen_s(int *fd, const char *path, int flags, int share, int mode);
errno_t __cdecl pawos_wsopen_s(int *fd, const wchar_t *path, int flags, int share, int mode);
#define _sopen_s pawos_sopen_s
#define _wsopen_s pawos_wsopen_s

/* What the archives inside can be packed with */
#define HAVE_ZLIB_H 1
#define HAVE_LIBZ 1
#define HAVE_BZLIB_H 1
#define HAVE_LIBBZ2 1
#define HAVE_LZMA_H 1
#define HAVE_LIBLZMA 1
#define HAVE_ZSTD_H 1
#define HAVE_LIBZSTD 1

/* Password locked zip files */
#define HAVE_LIBMBEDCRYPTO 1
#define HAVE_MBEDTLS_AES_H 1
#define HAVE_MBEDTLS_MD_H 1
#define HAVE_MBEDTLS_PKCS5_H 1
#define ARCHIVE_CRYPTO_SHA1_MBEDTLS 1
#define ARCHIVE_CRYPTO_SHA256_MBEDTLS 1

/* Unix types our headers don't have (same choice as libarchive's own Windows build) */
typedef unsigned short mode_t;
typedef short gid_t;
typedef short uid_t;
typedef short id_t;
