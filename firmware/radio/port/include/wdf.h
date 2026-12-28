/* SPDX-License-Identifier: MIT */
#ifndef G9_BCM_PORT_WDF_H
#define G9_BCM_PORT_WDF_H

/*
 * Minimal freestanding KMDF/WDF type & fail-closed stub declarations.
 * No KMDF runtime exists in Mu UEFI; every registry or device-framework
 * function fails closed.
 */

#include "ntddk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef PVOID WDFDEVICE;
typedef PVOID WDFDRIVER;
typedef PVOID WDFKEY;
typedef PVOID WDFIOTARGET;
typedef PVOID PWDF_OBJECT_ATTRIBUTES;

#define WDF_NO_OBJECT_ATTRIBUTES ((PWDF_OBJECT_ATTRIBUTES)NULL)

typedef enum _WDF_DEVICE_FAILED_ACTION {
    WdfDeviceFailedUndefined = 0,
    WdfDeviceFailedAttemptRestart = 1,
    WdfDeviceFailedNoRestart = 2
} WDF_DEVICE_FAILED_ACTION;

WDFDRIVER WdfGetDriver(VOID);
NTSTATUS WdfDriverOpenParametersRegistryKey(
    WDFDRIVER Driver,
    ULONG DesiredAccess,
    PWDF_OBJECT_ATTRIBUTES KeyAttributes,
    WDFKEY *Key);
NTSTATUS WdfRegistryQueryULong(
    WDFKEY Key,
    PCUNICODE_STRING ValueName,
    PULONG Value);
NTSTATUS WdfRegistryQueryValue(
    WDFKEY Key,
    PCUNICODE_STRING ValueName,
    ULONG ValueLength,
    PVOID Value,
    PULONG ValueLengthQueried,
    PULONG ValueType);
NTSTATUS WdfRegistryAssignULong(
    WDFKEY Key,
    PCUNICODE_STRING ValueName,
    ULONG Value);
NTSTATUS WdfRegistryAssignValue(
    WDFKEY Key,
    PCUNICODE_STRING ValueName,
    ULONG ValueType,
    ULONG ValueLength,
    PVOID Value);
VOID WdfRegistryClose(WDFKEY Key);
VOID WdfDeviceSetFailed(WDFDEVICE Device, WDF_DEVICE_FAILED_ACTION FailedAction);

#ifdef __cplusplus
}
#endif

#endif /* G9_BCM_PORT_WDF_H */
