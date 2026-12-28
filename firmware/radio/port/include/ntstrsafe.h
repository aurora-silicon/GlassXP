/* SPDX-License-Identifier: MIT */
#ifndef G9_BCM_PORT_NTSTRSAFE_H
#define G9_BCM_PORT_NTSTRSAFE_H

#include "ntddk.h"

#ifdef __cplusplus
extern "C" {
#endif

NTSTATUS RtlStringCbLengthA(PCSTR psz, SIZE_T cbMax, SIZE_T *pcbLength);
NTSTATUS RtlStringCbPrintfA(PCHAR pszDest, SIZE_T cbDest, PCSTR pszFormat, ...);

#ifdef __cplusplus
}
#endif

#endif /* G9_BCM_PORT_NTSTRSAFE_H */
