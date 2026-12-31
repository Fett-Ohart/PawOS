/* The few parts of Mbed TLS that PawOS Backup is built with */
#pragma once
#include <limits.h>
#define MBEDTLS_AES_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_GCM_C
#define MBEDTLS_SHA256_C
#if defined(__x86_64__) && defined(__GNUC__)
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_AESNI_C
#endif
