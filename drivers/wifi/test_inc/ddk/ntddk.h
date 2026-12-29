/*
 * Host-emulation-only DDK type definitions used exclusively by e2e_host_test.c
 * when compiling wifi_kernel.c with -DGXP_WIFI_HOST_TEST -I./test_inc.
 * Production x86 builds compile against MinGW-w64's real <ddk/ntddk.h>.
 */
#ifndef GLASSXP_WIFI_TEST_NTDDK_H
#define GLASSXP_WIFI_TEST_NTDDK_H

#include <stdint.h>
#include <stddef.h>

typedef void      VOID;
typedef void     *PVOID;
typedef uint8_t   UCHAR;
typedef uint16_t  USHORT;
typedef uint32_t  ULONG;
typedef uint32_t *PULONG;
typedef int32_t   NTSTATUS;

#define STATUS_SUCCESS              ((NTSTATUS)0x00000000)
#define STATUS_DEVICE_BUSY          ((NTSTATUS)0x80000011)
#define STATUS_INVALID_PARAMETER    ((NTSTATUS)0xC000000D)
#define STATUS_BUFFER_TOO_SMALL     ((NTSTATUS)0xC0000023)
#define STATUS_DEVICE_NOT_READY     ((NTSTATUS)0xC00000A3)
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184)
#define STATUS_IO_DEVICE_ERROR      ((NTSTATUS)0xC0000185)

#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)

#endif /* GLASSXP_WIFI_TEST_NTDDK_H */
