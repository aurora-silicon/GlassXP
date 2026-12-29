/* Minimal host-test DDK shim for compiling panel_kernel.c verbatim on host. */
#ifndef GXP_PANEL_TEST_NTDDK_H
#define GXP_PANEL_TEST_NTDDK_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t  UCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef uint32_t *PULONG;
typedef int32_t  LONG;
typedef int32_t  NTSTATUS;
typedef void     VOID;
typedef void    *PVOID;
typedef uint8_t  KIRQL;

#define PASSIVE_LEVEL              ((KIRQL)0u)
#define DISPATCH_LEVEL             ((KIRQL)2u)

#define NT_SUCCESS(s)              (((NTSTATUS)(s)) >= 0)

#define STATUS_SUCCESS             ((NTSTATUS)0x00000000L)
#define STATUS_INFO_LENGTH_MISMATCH ((NTSTATUS)0xC0000004L)
#define STATUS_INVALID_PARAMETER   ((NTSTATUS)0xC000000DL)
#define STATUS_NO_SUCH_DEVICE      ((NTSTATUS)0xC000000EL)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#define STATUS_ACCESS_DENIED       ((NTSTATUS)0xC0000022L)
#define STATUS_BUFFER_TOO_SMALL    ((NTSTATUS)0xC0000023L)
#define STATUS_DEVICE_DATA_ERROR   ((NTSTATUS)0xC000009CL)
#define STATUS_DEVICE_NOT_READY    ((NTSTATUS)0xC00000A3L)
#define STATUS_SHARING_VIOLATION   ((NTSTATUS)0xC0000043L)
#define STATUS_NOT_SUPPORTED       ((NTSTATUS)0xC00000BBL)
#define STATUS_IO_DEVICE_ERROR     ((NTSTATUS)0xC0000185L)
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184L)
#define STATUS_DEVICE_BUSY         ((NTSTATUS)0x80000011L)

extern KIRQL gxp_panel_test_irql(VOID);
#define KeGetCurrentIrql() gxp_panel_test_irql()

#endif /* GXP_PANEL_TEST_NTDDK_H */
