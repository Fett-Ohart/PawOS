/*
 * PROJECT:     PawOS Kernel Security Support Provider Interface Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The few parts of Mbed TLS that the random number generator uses
 */

#pragma once

/* AES-256 in counter mode (NIST SP 800-90A CTR_DRBG) and SHA-512, nothing else */
#define MBEDTLS_AES_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_SHA512_C

/* Constant tables: nothing is built on first use, so no locking is needed */
#define MBEDTLS_AES_ROM_TABLES
#define MBEDTLS_CIPHER_MODE_CTR

/* mbedtls_platform_zeroize is in rng.c, on top of RtlSecureZeroMemory */
#define MBEDTLS_PLATFORM_ZEROIZE_ALT
#define MBEDTLS_DEPRECATED_REMOVED
