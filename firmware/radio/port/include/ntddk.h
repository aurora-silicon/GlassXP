/* SPDX-License-Identifier: MIT */
#ifndef G9_BCM_PORT_NTDDK_H
#define G9_BCM_PORT_NTDDK_H

/*
 * Freestanding Windows WDK / NT kernel compatibility layer for running
 * MIT Glass AppleBcmWifiHardware.c in a single-thread polled ARM64 Mu UEFI
 * application.
 *
 * Compiles with both:
 *   - clang --target=aarch64-windows-msvc -ffreestanding -fshort-wchar -fno-builtin
 *   - gcc / clang on LP64 or LLP64 hosts (header/syntax compatibility)
 */

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#include "g9_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * Calling convention / compiler annotations
 * ========================================================================== */

#ifndef VOID
#define VOID void
#endif

#ifndef CONST
#define CONST const
#endif

#ifndef NTAPI
#define NTAPI
#endif

#ifndef FORCEINLINE
#if defined(_MSC_VER) && !defined(__clang__)
#define FORCEINLINE static __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define FORCEINLINE static inline __attribute__((always_inline))
#else
#define FORCEINLINE static inline
#endif
#endif

#ifndef UNREFERENCED_PARAMETER
#define UNREFERENCED_PARAMETER(P) ((void)(P))
#endif

#ifndef C_ASSERT
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define C_ASSERT(e) _Static_assert((e), #e)
#else
#define C_ASSERT(e) typedef char __g9_c_assert_[(e) ? 1 : -1]
#endif
#endif

#ifndef RTL_NUMBER_OF
#define RTL_NUMBER_OF(A) (sizeof(A) / sizeof((A)[0]))
#endif

#ifndef ARRAYSIZE
#define ARRAYSIZE(A) RTL_NUMBER_OF(A)
#endif

/* ==========================================================================
 * Exact-width Windows NT primitive types
 *
 * On aarch64-windows-msvc (LLP64), `long` is 32 bits, matching Windows WDK
 * ULONG/LONG and %lx/%lu/%ld format specifiers verbatim. On LP64 hosts where
 * `long` is 64 bits, fall back to int32_t/uint32_t so struct layouts and
 * register widths remain strictly 32-bit.
 * ========================================================================== */

typedef void *PVOID;
typedef const void *PCVOID;
typedef char CHAR, *PCHAR;
typedef const char *PCSTR;
typedef unsigned char UCHAR, *PUCHAR;
typedef unsigned char BOOLEAN, *PBOOLEAN;
typedef short SHORT, *PSHORT;
typedef unsigned short USHORT, *PUSHORT;
typedef int INT, *PINT;
typedef unsigned int UINT, *PUINT;
typedef int32_t INT32;
typedef uint32_t UINT32;

#if defined(_WIN32) || defined(__LLP64__) || \
    (defined(__SIZEOF_LONG__) && __SIZEOF_LONG__ == 4)
typedef long LONG, *PLONG;
typedef unsigned long ULONG, *PULONG;
#else
typedef int32_t LONG, *PLONG;
typedef uint32_t ULONG, *PULONG;
#endif

typedef int64_t LONGLONG, LONG64, *PLONGLONG;
typedef uint64_t ULONGLONG, ULONG64, *PULONGLONG, *PULONG64;
typedef uintptr_t ULONG_PTR, *PULONG_PTR;
typedef intptr_t LONG_PTR, *PLONG_PTR;
typedef size_t SIZE_T, *PSIZE_T;

#if defined(_WIN32) || (defined(__SIZEOF_WCHAR_T__) && __SIZEOF_WCHAR_T__ == 2)
typedef wchar_t WCHAR;
#else
typedef uint16_t WCHAR;
#endif
typedef WCHAR *PWSTR;
typedef const WCHAR *PCWSTR;

typedef LONG NTSTATUS;
typedef UCHAR KIRQL, *PKIRQL;
typedef ULONG_PTR KSPIN_LOCK, *PKSPIN_LOCK;

#ifndef FALSE
#define FALSE ((BOOLEAN)0)
#endif
#ifndef TRUE
#define TRUE ((BOOLEAN)1)
#endif

#ifndef MAXULONG
#define MAXULONG ((ULONG)0xFFFFFFFFUL)
#endif

#ifndef PAGE_SIZE
#define PAGE_SIZE 0x1000u
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(LONG) == 4, "NT LONG must be 32-bit");
_Static_assert(sizeof(ULONG) == 4, "NT ULONG must be 32-bit");
_Static_assert(sizeof(NTSTATUS) == 4, "NTSTATUS must be 32-bit");
_Static_assert(sizeof(ULONG64) == 8, "ULONG64 must be 64-bit");
_Static_assert(sizeof(SIZE_T) == 8, "SIZE_T must be 64-bit on ARM64");
_Static_assert(sizeof(WCHAR) == 2, "WCHAR must be 16-bit (-fshort-wchar)");
#endif

typedef union _LARGE_INTEGER {
    struct {
        ULONG LowPart;
        LONG HighPart;
    };
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

typedef LARGE_INTEGER PHYSICAL_ADDRESS, *PPHYSICAL_ADDRESS;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} UNICODE_STRING, *PUNICODE_STRING;
typedef const UNICODE_STRING *PCUNICODE_STRING;

#define DECLARE_CONST_UNICODE_STRING(_var, _string)                            \
    const UNICODE_STRING _var = {                                              \
        (USHORT)(sizeof(_string) - sizeof(WCHAR)),                             \
        (USHORT)sizeof(_string),                                               \
        (PWSTR)(_string)                                                       \
    }

/* ==========================================================================
 * Exact Windows NTSTATUS values
 * ========================================================================== */

#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)

#define STATUS_SUCCESS                    ((NTSTATUS)0x00000000L)
#define STATUS_TIMEOUT                    ((NTSTATUS)0x00000102L)
#define STATUS_DATATYPE_MISALIGNMENT      ((NTSTATUS)0x80000002L)
#define STATUS_BUFFER_OVERFLOW            ((NTSTATUS)0x80000005L)
#define STATUS_DEVICE_BUSY                ((NTSTATUS)0x80000011L)
#define STATUS_UNSUCCESSFUL               ((NTSTATUS)0xC0000001L)
#define STATUS_INVALID_PARAMETER          ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST     ((NTSTATUS)0xC0000010L)
#define STATUS_BUFFER_TOO_SMALL           ((NTSTATUS)0xC0000023L)
#define STATUS_OBJECT_NAME_NOT_FOUND      ((NTSTATUS)0xC0000034L)
#define STATUS_INVALID_IMAGE_FORMAT       ((NTSTATUS)0xC000007BL)
#define STATUS_INSUFFICIENT_RESOURCES     ((NTSTATUS)0xC000009AL)
#define STATUS_DEVICE_DATA_ERROR          ((NTSTATUS)0xC000009CL)
#define STATUS_DEVICE_NOT_CONNECTED       ((NTSTATUS)0xC000009DL)
#define STATUS_DEVICE_NOT_READY           ((NTSTATUS)0xC00000A3L)
#define STATUS_IO_TIMEOUT                 ((NTSTATUS)0xC00000B5L)
#define STATUS_NOT_SUPPORTED              ((NTSTATUS)0xC00000BBL)
#define STATUS_DEVICE_CONFIGURATION_ERROR ((NTSTATUS)0xC0000182L)
#define STATUS_INVALID_DEVICE_STATE       ((NTSTATUS)0xC0000184L)
#define STATUS_IO_DEVICE_ERROR            ((NTSTATUS)0xC0000185L)
#define STATUS_DEVICE_PROTOCOL_ERROR      ((NTSTATUS)0xC0000186L)
#define STATUS_NOT_FOUND                  ((NTSTATUS)0xC0000225L)
#define STATUS_POWER_STATE_INVALID        ((NTSTATUS)0xC00002D3L)

/* ==========================================================================
 * IRQL, pool, registry, IOCTL, debug print constants
 * ========================================================================== */

#define PASSIVE_LEVEL   ((KIRQL)0)
#define APC_LEVEL       ((KIRQL)1)
#define DISPATCH_LEVEL  ((KIRQL)2)

#define POOL_FLAG_NON_PAGED 0x0000000000000040ULL

#define DPFLTR_IHVDRIVER_ID 77u
#define DPFLTR_ERROR_LEVEL   0u
#define DPFLTR_WARNING_LEVEL 1u
#define DPFLTR_TRACE_LEVEL   2u
#define DPFLTR_INFO_LEVEL    3u

#define KEY_READ      0x00020019UL
#define KEY_SET_VALUE 0x00000002UL
#define REG_NONE      0UL
#define REG_BINARY    3UL
#define REG_DWORD     4UL

#define FILE_DEVICE_UNKNOWN 0x00000022UL
#define METHOD_BUFFERED     0UL
#define FILE_ANY_ACCESS     0UL
#define CTL_CODE(DeviceType, Function, Method, Access)                         \
    (((ULONG)(DeviceType) << 16) | ((ULONG)(Access) << 14) |                   \
     ((ULONG)(Function) << 2) | (ULONG)(Method))

#define PCI_WHICHSPACE_CONFIG 0UL

#define IO_NO_INCREMENT 0

typedef enum _MEMORY_CACHING_TYPE {
    MmNonCached = 0,
    MmCached = 1,
    MmWriteCombined = 2,
    MmMaximumCacheType = 3
} MEMORY_CACHING_TYPE;

typedef enum _EVENT_TYPE {
    NotificationEvent = 0,
    SynchronizationEvent = 1
} EVENT_TYPE;

typedef enum _KWAIT_REASON {
    Executive = 0
} KWAIT_REASON;

typedef enum _MODE {
    KernelMode = 0,
    UserMode = 1
} KPROCESSOR_MODE;

/* ==========================================================================
 * PCI Bus Interface (BUS_INTERFACE_STANDARD)
 * ========================================================================== */

typedef ULONG (*PGET_SET_DEVICE_DATA)(
    PVOID Context,
    ULONG DataType,
    PVOID Buffer,
    ULONG Offset,
    ULONG Length);

typedef struct _BUS_INTERFACE_STANDARD {
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PVOID InterfaceReference;
    PVOID InterfaceDereference;
    PVOID TranslateBusAddress;
    PVOID GetDmaAdapter;
    PGET_SET_DEVICE_DATA SetBusData;
    PGET_SET_DEVICE_DATA GetBusData;
} BUS_INTERFACE_STANDARD, *PBUS_INTERFACE_STANDARD;

/* ==========================================================================
 * Dispatcher objects (KEVENT / KMUTEX) and EX_RUNDOWN_REF
 *
 * Type tags allow KeWaitForSingleObject() to dispatch cleanly between events
 * and mutexes in single-thread polled mode.
 * Zero-initialized EX_RUNDOWN_REF (Count == 0) is open with 0 active holders,
 * matching Windows NT kernel semantics.
 * ========================================================================== */

#define G9_DISP_TYPE_EVENT_NOTIFICATION 0u
#define G9_DISP_TYPE_EVENT_SYNC         1u
#define G9_DISP_TYPE_MUTEX              2u

typedef struct _DISPATCHER_HEADER {
    UCHAR Type;
    UCHAR Reserved[3];
    LONG SignalState;
} DISPATCHER_HEADER;

typedef struct _KEVENT {
    DISPATCHER_HEADER Header;
} KEVENT, *PKEVENT;

typedef struct _KMUTEX {
    DISPATCHER_HEADER Header;
    ULONG Depth;
} KMUTEX, *PKMUTEX;

typedef struct _EX_RUNDOWN_REF {
    ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;

/* ==========================================================================
 * ARM64 memory barriers, MMIO register accessors, and Interlocked atomics
 * ========================================================================== */

FORCEINLINE VOID KeMemoryBarrier(VOID)
{
#if defined(__aarch64__) || defined(_M_ARM64)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

FORCEINLINE UCHAR READ_REGISTER_UCHAR(volatile UCHAR *Register)
{
    UCHAR val;
    KeMemoryBarrier();
    val = *Register;
    KeMemoryBarrier();
    return val;
}

FORCEINLINE USHORT READ_REGISTER_USHORT(volatile USHORT *Register)
{
    USHORT val;
    KeMemoryBarrier();
    val = *Register;
    KeMemoryBarrier();
    return val;
}

FORCEINLINE ULONG READ_REGISTER_ULONG(volatile ULONG *Register)
{
    ULONG val;
    KeMemoryBarrier();
    val = *Register;
    KeMemoryBarrier();
    return val;
}

FORCEINLINE VOID WRITE_REGISTER_UCHAR(volatile UCHAR *Register, UCHAR Value)
{
    KeMemoryBarrier();
    *Register = Value;
    KeMemoryBarrier();
}

FORCEINLINE VOID WRITE_REGISTER_USHORT(volatile USHORT *Register, USHORT Value)
{
    KeMemoryBarrier();
    *Register = Value;
    KeMemoryBarrier();
}

FORCEINLINE VOID WRITE_REGISTER_ULONG(volatile ULONG *Register, ULONG Value)
{
    KeMemoryBarrier();
    *Register = Value;
    KeMemoryBarrier();
}

FORCEINLINE LONG ReadAcquire(const volatile LONG *Source)
{
    return __atomic_load_n(Source, __ATOMIC_ACQUIRE);
}

FORCEINLINE VOID WriteRelease(volatile LONG *Destination, LONG Value)
{
    __atomic_store_n(Destination, Value, __ATOMIC_RELEASE);
}

FORCEINLINE LONG InterlockedIncrement(volatile LONG *Addend)
{
    return __atomic_add_fetch(Addend, 1, __ATOMIC_SEQ_CST);
}

FORCEINLINE LONG InterlockedDecrement(volatile LONG *Addend)
{
    return __atomic_sub_fetch(Addend, 1, __ATOMIC_SEQ_CST);
}

FORCEINLINE LONG InterlockedExchange(volatile LONG *Target, LONG Value)
{
    return __atomic_exchange_n(Target, Value, __ATOMIC_SEQ_CST);
}

FORCEINLINE LONG InterlockedExchangeAdd(volatile LONG *Addend, LONG Value)
{
    return __atomic_fetch_add(Addend, Value, __ATOMIC_SEQ_CST);
}

FORCEINLINE LONG InterlockedOr(volatile LONG *Destination, LONG Value)
{
    return __atomic_fetch_or(Destination, Value, __ATOMIC_SEQ_CST);
}

FORCEINLINE LONG InterlockedCompareExchange(volatile LONG *Destination,
                                            LONG Exchange,
                                            LONG Comparand)
{
    LONG expected = Comparand;
    (void)__atomic_compare_exchange_n(Destination, &expected, Exchange, 0,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

/* ==========================================================================
 * Runtime functions implemented in g9_bcm_runtime.c
 * ========================================================================== */

ULONG DbgPrintEx(ULONG ComponentId, ULONG Level, PCSTR Format, ...);

VOID RtlZeroMemory(PVOID Destination, SIZE_T Length);
VOID RtlCopyMemory(PVOID Destination, CONST VOID *Source, SIZE_T Length);
BOOLEAN RtlEqualMemory(CONST VOID *Source1, CONST VOID *Source2, SIZE_T Length);
PVOID RtlSecureZeroMemory(PVOID ptr, SIZE_T cnt);
VOID RtlInitUnicodeString(PUNICODE_STRING DestinationString,
                          PCWSTR SourceString);

PVOID ExAllocatePool2(ULONG64 Flags, SIZE_T NumberOfBytes, ULONG Tag);
VOID ExFreePoolWithTag(PVOID P, ULONG Tag);

VOID ExInitializeRundownProtection(PEX_RUNDOWN_REF RunRef);
VOID ExReInitializeRundownProtection(PEX_RUNDOWN_REF RunRef);
BOOLEAN ExAcquireRundownProtection(PEX_RUNDOWN_REF RunRef);
VOID ExReleaseRundownProtection(PEX_RUNDOWN_REF RunRef);
VOID ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF RunRef);

KIRQL KeGetCurrentIrql(VOID);
PVOID PsGetCurrentThread(VOID);

VOID KeInitializeSpinLock(PKSPIN_LOCK SpinLock);
VOID KeAcquireSpinLock(PKSPIN_LOCK SpinLock, PKIRQL OldIrql);
VOID KeReleaseSpinLock(PKSPIN_LOCK SpinLock, KIRQL NewIrql);

VOID KeInitializeEvent(PKEVENT Event, EVENT_TYPE Type, BOOLEAN State);
LONG KeSetEvent(PKEVENT Event, LONG Increment, BOOLEAN Wait);
VOID KeClearEvent(PKEVENT Event);

VOID KeInitializeMutex(PKMUTEX Mutex, ULONG Level);
LONG KeReleaseMutex(PKMUTEX Mutex, BOOLEAN Wait);

NTSTATUS KeWaitForSingleObject(PVOID Object,
                               KWAIT_REASON WaitReason,
                               KPROCESSOR_MODE WaitMode,
                               BOOLEAN Alertable,
                               PLARGE_INTEGER Timeout);

NTSTATUS KeDelayExecutionThread(KPROCESSOR_MODE WaitMode,
                                BOOLEAN Alertable,
                                PLARGE_INTEGER Interval);
VOID KeStallExecutionProcessor(ULONG MicroSeconds);

ULONG64 KeQueryInterruptTime(VOID);
LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER PerformanceFrequency);

/* Internal config bridge used by AppleBcmWifiPortInitContext and fallback. */
ULONG G9BcmPortBusGetData(PVOID Context, ULONG DataType, PVOID Buffer,
                          ULONG Offset, ULONG Length);
ULONG G9BcmPortBusSetData(PVOID Context, ULONG DataType, PVOID Buffer,
                          ULONG Offset, ULONG Length);

#ifdef __cplusplus
}
#endif

#endif /* G9_BCM_PORT_NTDDK_H */
