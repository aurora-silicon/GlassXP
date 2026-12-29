/* SPDX-License-Identifier: MIT */
#ifndef APPLE_BCM_WIFI_H
#define APPLE_BCM_WIFI_H

/*
 * Freestanding ARM64 Mu UEFI device-context header for MIT Glass
 * AppleBcmWifiHardware.c.
 *
 * Prunes Windows NetAdapterCx, WiFiCx, WDI TLV, and KMDF timer/work-item
 * members while retaining 100% of the hardware, PCI safety gate, DART arena,
 * and in-memory telemetry fields that AppleBcmWifiHardware.c depends on.
 */

#include <ntddk.h>
#include <wdf.h>

#include "AppleBcmWifiCore.h"
#include "AppleBcmWifiTelemetry.h"
#include "WifiCountry.h"
#include "AppleBcmDartClient.h"
#include "AppleBcmWifiHardware.h"

#ifdef __cplusplus
extern "C" {
#endif

#define APPLE_BCM_WIFI_POOL_TAG 0x66576D42UL /* 'fWmB' / "BmWf" */

/* Physical BAR0/ChipCommon/PCIe2 offsets. */
#define APPLE_BCM_WIFI_PHYS_BAR0_BACKPLANE_WINDOW  0x80u
#define APPLE_BCM_WIFI_PHYS_BAR0_PCIE2_OFFSET      0x2000u
#define APPLE_BCM_WIFI_PHYS_BAR0_CHIPCOMMON_OFFSET 0x3000u
#define APPLE_BCM_WIFI_CHIPCOMMON_ID_OFFSET        0x0000u
#define APPLE_BCM_WIFI_CHIPCOMMON_EROM_OFFSET      0x00fcu
#define APPLE_BCM_WIFI_EROM_MAX_WORDS              1024u

struct _APPLE_BCM_WIFI_DEVICE_CONTEXT;

/*
 * Optional host callbacks invoked by the hardware engine on RX frames,
 * firmware events (e.g. WLC_E_ESCAN_RESULT, WLC_E_LINK), TX space, runtime
 * traps, and telemetry publish points. Leave zeroed if unused; all dispatch
 * helpers handle NULL callbacks cleanly.
 */
typedef struct _APPLE_BCM_WIFI_PORT_CALLBACKS {
    PVOID UserContext;
    BOOLEAN (*OnRxFrame)(struct _APPLE_BCM_WIFI_DEVICE_CONTEXT *Context,
                         const UCHAR *Frame,
                         ULONG FrameLength);
    VOID (*OnFlushRx)(struct _APPLE_BCM_WIFI_DEVICE_CONTEXT *Context);
    VOID (*OnTxSpaceAvailable)(struct _APPLE_BCM_WIFI_DEVICE_CONTEXT *Context);
    VOID (*OnEvent)(struct _APPLE_BCM_WIFI_DEVICE_CONTEXT *Context,
                    const struct apple_bcm_wifi_event *Event);
    VOID (*OnRuntimeRecovery)(struct _APPLE_BCM_WIFI_DEVICE_CONTEXT *Context,
                              ULONG TrapAddress);
    VOID (*OnTelemetryPublish)(struct _APPLE_BCM_WIFI_DEVICE_CONTEXT *Context,
                               uint32_t Site,
                               BOOLEAN Flush);
} APPLE_BCM_WIFI_PORT_CALLBACKS, *PAPPLE_BCM_WIFI_PORT_CALLBACKS;

typedef struct _APPLE_BCM_WIFI_DEVICE_CONTEXT {
    WDFDEVICE Device;
    PUCHAR Bar0;
    ULONG Bar0Length;
    PHYSICAL_ADDRESS Bar0Physical;
    PUCHAR Bar2;
    ULONG Bar2Length;
    PHYSICAL_ADDRESS Bar2Physical;

    BUS_INTERFACE_STANDARD BusInterface;
    BOOLEAN BusInterfaceAcquired;
    BOOLEAN SyntheticDevice;
    BOOLEAN FirmwareReady;
    BOOLEAN DartClientActive;

    struct apple_bcm_wifi_erom_result Erom;
    struct apple_bcm_wifi_otp_identity OtpIdentity;
    char ChipRevisionLetter;
    ULONG ChipCommonId;
    struct apple_bcm_wifi_start_telemetry_v1 StartTelemetry;

    /* DART client + single DMA arena (backed by g9_dma_*). */
    APPLE_BCM_DART_CLIENT DartClient;
    APPLE_BCM_DART_ARENA Arena;

    /* Physical bring-up state (AppleBcmWifiHardware.h). */
    APPLE_BCM_WIFI_HARDWARE Hardware;

    /* BAR access gate and runtime rundown (fail-closed protection). */
    volatile LONG HwBarGateClosed;
    volatile LONG HwClosing;
    EX_RUNDOWN_REF HwRundown;
    BOOLEAN HwRundownWaited;
    BOOLEAN InPlaceReattachPending;
    BOOLEAN SuppressGetVerSetFailed;
    ULONG ReattachAttempt;
    volatile LONG RuntimeRecoveryInProgress;
    volatile LONG ConsecutiveIoctlTimeouts;
    PVOID RuntimeRecoveryThread;
    volatile LONG HwBarGateRefusals;
    ULONG QuiesceSiteThisStart;

    /* MAC address state. */
    UCHAR MacAddress[6];
    BOOLEAN MacAddressValid;
    UCHAR PermanentMac[6];
    BOOLEAN PermanentMacValid;
    UCHAR ProvisionedMac[6];
    BOOLEAN ProvisionedMacValid;

    /* Regulatory country state. */
    char ActiveCountry[2];
    BOOLEAN ActiveCountryValid;
    BOOLEAN CountryPinned;
    enum apple_wifi_country_source ActiveCountrySource;
    int32_t ActiveCountryRev;

    /* Host application callbacks for polled RX / events / diagnostics. */
    APPLE_BCM_WIFI_PORT_CALLBACKS PortCallbacks;
} APPLE_BCM_WIFI_DEVICE_CONTEXT, *PAPPLE_BCM_WIFI_DEVICE_CONTEXT;

VOID AppleBcmWifiScheduleRuntimeRecovery(
    PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
    ULONG TrapAddress);

/*
 * Convenience initialization helper for the UEFI caller:
 *   - Zeroes *Context (opening HwRundown and HwBarGateClosed = 0)
 *   - Binds BAR0 / BAR2 pointers, lengths, and physical addresses
 *   - Wires Context->BusInterface.{GetBusData,SetBusData} to g9_config_read/write
 *     and sets Context->BusInterfaceAcquired = TRUE (only if Bar0 != NULL &&
 *     Bar0Length != 0; otherwise fails closed and returns STATUS_INVALID_PARAMETER).
 *
 * Does NOT perform any PCI enumeration, BAR assignment, DART creation, or MMIO.
 */
NTSTATUS AppleBcmWifiPortInitContext(
    PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
    PUCHAR Bar0,
    ULONG Bar0Length,
    ULONG64 Bar0Physical,
    PUCHAR Bar2,
    ULONG Bar2Length,
    ULONG64 Bar2Physical);

/*
 * Optionally pin an expected DART IOVA partition on Context->DartClient before
 * AppleBcmDartArenaCreate(), so AppleBcmDartArenaCreate() rejects any IOVA
 * outside [PartitionBase, PartitionBase + PartitionLength).
 */
NTSTATUS AppleBcmWifiPortSetDartPartition(
    PAPPLE_BCM_DART_CLIENT Client,
    uint64_t PartitionBase,
    uint64_t PartitionLength);

#ifdef __cplusplus
}
#endif

#endif /* APPLE_BCM_WIFI_H */
