/* SPDX-License-Identifier: MIT */
#ifndef G9_BCM_PORT_BCRYPT_H
#define G9_BCM_PORT_BCRYPT_H

#include "ntddk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef PVOID BCRYPT_ALG_HANDLE;

#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x00000002UL

/* Implemented in g9_bcm_runtime.c strictly over g9_random(); fails closed on
 * invalid arguments, unsupported flags, or g9_random() != 1. */
NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE hAlgorithm,
                         PUCHAR pbBuffer,
                         ULONG cbBuffer,
                         ULONG dwFlags);

#ifdef __cplusplus
}
#endif

#endif /* G9_BCM_PORT_BCRYPT_H */
