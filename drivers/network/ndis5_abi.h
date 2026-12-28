/*
 * Self-contained NT 5.0 / 5.1 / 5.2 (WDK 3790) NDIS 5.0 / 5.1 miniport ABI
 * header for GlassXP (AMD64 primary + x86 regression).
 *
 * Avoids MinGW-w64 14's ddk/ndis.h syntax typo (NdisMWanIndicateReceiveComplete)
 * while asserting exact WDK 3790 / NT 5.x struct sizes and field offsets at
 * compile time on both AMD64 and x86. Uses direct NDIS.SYS exports wherever
 * available rather than internal NDIS_MINIPORT_BLOCK macros.
 */
#ifndef GLASSXP_NDIS5_ABI_H
#define GLASSXP_NDIS5_ABI_H

#include <ddk/ntddk.h>
#include <ntddndis.h>

#ifndef NDISAPI
#define NDISAPI DECLSPEC_IMPORT
#endif

typedef unsigned int UINT, *PUINT;
typedef PVOID NDIS_HANDLE, *PNDIS_HANDLE;
typedef int   NDIS_STATUS, *PNDIS_STATUS;
typedef PHYSICAL_ADDRESS NDIS_PHYSICAL_ADDRESS, *PNDIS_PHYSICAL_ADDRESS;
typedef MDL   NDIS_BUFFER, *PNDIS_BUFFER;
typedef UNICODE_STRING NDIS_STRING, *PNDIS_STRING;

/* NDIS status codes */
#define NDIS_STATUS_SUCCESS                   ((NDIS_STATUS)0x00000000L)
#define NDIS_STATUS_PENDING                   ((NDIS_STATUS)0x00000103L)
#define NDIS_STATUS_NOT_RECOGNIZED            ((NDIS_STATUS)0x00010001L)
#define NDIS_STATUS_NOT_COPIED                ((NDIS_STATUS)0x00010002L)
#define NDIS_STATUS_ONLINE                    ((NDIS_STATUS)0x40010003L)
#define NDIS_STATUS_RESET_START               ((NDIS_STATUS)0x40010004L)
#define NDIS_STATUS_RESET_END                 ((NDIS_STATUS)0x40010005L)
#define NDIS_STATUS_MEDIA_CONNECT             ((NDIS_STATUS)0x4001000BL)
#define NDIS_STATUS_MEDIA_DISCONNECT          ((NDIS_STATUS)0x4001000CL)
#define NDIS_STATUS_HARDWARE_LINE_UP          ((NDIS_STATUS)0x4001000DL)
#define NDIS_STATUS_HARDWARE_LINE_DOWN        ((NDIS_STATUS)0x4001000EL)
#define NDIS_STATUS_FAILURE                   ((NDIS_STATUS)0xC0000001L)
#define NDIS_STATUS_RESOURCES                 ((NDIS_STATUS)0xC000009AL)
#define NDIS_STATUS_NOT_SUPPORTED             ((NDIS_STATUS)0xC00000BBL)
#define NDIS_STATUS_INVALID_PACKET            ((NDIS_STATUS)0xC001000FL)
#define NDIS_STATUS_ADAPTER_NOT_FOUND         ((NDIS_STATUS)0xC0010006L)
#define NDIS_STATUS_OPEN_FAILED               ((NDIS_STATUS)0xC0010007L)
#define NDIS_STATUS_DEVICE_FAILED             ((NDIS_STATUS)0xC0010008L)
#define NDIS_STATUS_MULTICAST_FULL            ((NDIS_STATUS)0xC0010009L)
#define NDIS_STATUS_INVALID_LENGTH            ((NDIS_STATUS)0xC0010014L)
#define NDIS_STATUS_INVALID_DATA              ((NDIS_STATUS)0xC0010015L)
#define NDIS_STATUS_BUFFER_TOO_SHORT          ((NDIS_STATUS)0xC0010016L)
#define NDIS_STATUS_INVALID_OID               ((NDIS_STATUS)0xC0010017L)
#define NDIS_STATUS_BAD_VERSION               ((NDIS_STATUS)0xC0010004L)
#define NDIS_STATUS_UNSUPPORTED_MEDIA         ((NDIS_STATUS)0xC0010019L)
#define NDIS_STATUS_NOT_ACCEPTED              ((NDIS_STATUS)0x00010003L)

/* Miniport attribute flags */
#define NDIS_ATTRIBUTE_BUS_MASTER             0x00000002u
#define NDIS_ATTRIBUTE_DESERIALIZE            0x00000008u
#define NDIS_ATTRIBUTE_USES_SAFE_BUFFER_APIS  0x00000040u

/* Interface types */
typedef enum _NDIS_INTERFACE_TYPE {
    NdisInterfaceInternal = Internal,
    NdisInterfaceIsa      = Isa,
    NdisInterfaceEisa     = Eisa,
    NdisInterfaceMca      = MicroChannel,
    NdisInterfaceTurboChannel = TurboChannel,
    NdisInterfacePci      = PCIBus,
    NdisInterfacePcMcia   = PCMCIABus
} NDIS_INTERFACE_TYPE, *PNDIS_INTERFACE_TYPE;

/* DMA size */
typedef enum _NDIS_DMA_SIZE {
    NDIS_DMA_24BITS = 0,
    NDIS_DMA_32BITS = 1,
    NDIS_DMA_64BITS = 2
} NDIS_DMA_SIZE;

/* Interrupt mode */
typedef enum _NDIS_INTERRUPT_MODE {
    NdisInterruptLevelSensitive = LevelSensitive,
    NdisInterruptLatched        = Latched
} NDIS_INTERRUPT_MODE, *PNDIS_INTERRUPT_MODE;

/* PnP event */
typedef enum _NDIS_DEVICE_PNP_EVENT {
    NdisDevicePnPEventQueryRemoved = 0,
    NdisDevicePnPEventRemoved,
    NdisDevicePnPEventSurpriseRemoved,
    NdisDevicePnPEventQueryStopped,
    NdisDevicePnPEventStopped,
    NdisDevicePnPEventPowerProfileChanged,
    NdisDevicePnPEventMaximum
} NDIS_DEVICE_PNP_EVENT, *PNDIS_DEVICE_PNP_EVENT;

/* Spinlock */
typedef struct _NDIS_SPIN_LOCK {
    KSPIN_LOCK SpinLock;
    KIRQL      OldIrql;
} NDIS_SPIN_LOCK, *PNDIS_SPIN_LOCK;

/* Packet structures (exact WDK 3790 NT 5.x layout) */
typedef struct _NDIS_PACKET_POOL NDIS_PACKET_POOL, *PNDIS_PACKET_POOL;

typedef struct _NDIS_PACKET_PRIVATE {
    UINT              PhysicalCount;
    UINT              TotalLength;
    PNDIS_BUFFER      Head;
    PNDIS_BUFFER      Tail;
    PNDIS_PACKET_POOL Pool;
    UINT              Count;
    ULONG             Flags;
    BOOLEAN           ValidCounts;
    UCHAR             NdisPacketFlags;
    USHORT            NdisPacketOobOffset;
} NDIS_PACKET_PRIVATE, *PNDIS_PACKET_PRIVATE;

typedef struct _NDIS_PACKET {
    NDIS_PACKET_PRIVATE Private;
    union {
        struct {
            UCHAR MiniportReserved[2 * sizeof(PVOID)];
            UCHAR WrapperReserved[2 * sizeof(PVOID)];
        };
        struct {
            UCHAR MiniportReservedEx[3 * sizeof(PVOID)];
            UCHAR WrapperReservedEx[sizeof(PVOID)];
        };
        struct {
            UCHAR MacReserved[4 * sizeof(PVOID)];
        };
    };
    ULONG_PTR Reserved[2];
    UCHAR     ProtocolReserved[1];
} NDIS_PACKET, *PNDIS_PACKET, **PPNDIS_PACKET;

typedef struct _NDIS_PACKET_OOB_DATA {
    union {
        ULONGLONG TimeToSend;
        ULONGLONG TimeSent;
    };
    ULONGLONG   TimeReceived;
    UINT        HeaderSize;
    UINT        SizeMediaSpecificInfo;
    PVOID       MediaSpecificInformation;
    NDIS_STATUS Status;
} NDIS_PACKET_OOB_DATA, *PNDIS_PACKET_OOB_DATA;

/* Miniport interrupt block (exact WDK 3790 layout) */
typedef BOOLEAN (NTAPI *W_CHECK_FOR_HANG_HANDLER)(IN NDIS_HANDLE MiniportAdapterContext);
typedef VOID    (NTAPI *W_DISABLE_INTERRUPT_HANDLER)(IN NDIS_HANDLE MiniportAdapterContext);
typedef VOID    (NTAPI *W_ENABLE_INTERRUPT_HANDLER)(IN NDIS_HANDLE MiniportAdapterContext);
typedef VOID    (NTAPI *W_HALT_HANDLER)(IN NDIS_HANDLE MiniportAdapterContext);
typedef VOID    (NTAPI *W_HANDLE_INTERRUPT_HANDLER)(IN NDIS_HANDLE MiniportAdapterContext);
typedef NDIS_STATUS (NTAPI *W_INITIALIZE_HANDLER)(
    OUT PNDIS_STATUS OpenErrorStatus,
    OUT PUINT SelectedMediumIndex,
    IN PNDIS_MEDIUM MediumArray,
    IN UINT MediumArraySize,
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN NDIS_HANDLE WrapperConfigurationContext);
typedef VOID (NTAPI *W_ISR_HANDLER)(
    OUT PBOOLEAN InterruptRecognized,
    OUT PBOOLEAN QueueMiniportHandleInterrupt,
    IN NDIS_HANDLE MiniportAdapterContext);
typedef NDIS_STATUS (NTAPI *W_QUERY_INFORMATION_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_OID Oid,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength,
    OUT PULONG BytesWritten,
    OUT PULONG BytesNeeded);
typedef NDIS_STATUS (NTAPI *W_RECONFIGURE_HANDLER)(
    OUT PNDIS_STATUS OpenErrorStatus,
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_HANDLE WrapperConfigurationContext);
typedef NDIS_STATUS (NTAPI *W_RESET_HANDLER)(
    OUT PBOOLEAN AddressingReset,
    IN NDIS_HANDLE MiniportAdapterContext);
typedef NDIS_STATUS (NTAPI *W_SEND_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PNDIS_PACKET Packet,
    IN UINT Flags);
typedef NDIS_STATUS (NTAPI *W_SET_INFORMATION_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_OID Oid,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength,
    OUT PULONG BytesRead,
    OUT PULONG BytesNeeded);
typedef NDIS_STATUS (NTAPI *W_TRANSFER_DATA_HANDLER)(
    OUT PNDIS_PACKET Packet,
    OUT PUINT BytesTransferred,
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_HANDLE MiniportReceiveContext,
    IN UINT ByteOffset,
    IN UINT BytesToTransfer);
typedef VOID (NTAPI *W_RETURN_PACKET_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PNDIS_PACKET Packet);
typedef VOID (NTAPI *W_SEND_PACKETS_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PPNDIS_PACKET PacketArray,
    IN UINT NumberOfPackets);
typedef VOID (NTAPI *W_ALLOCATE_COMPLETE_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PVOID VirtualAddress,
    IN PNDIS_PHYSICAL_ADDRESS PhysicalAddress,
    IN ULONG Length,
    IN PVOID Context);
typedef VOID (NTAPI *W_CANCEL_SEND_PACKETS_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PVOID CancelId);
typedef VOID (NTAPI *W_PNP_EVENT_NOTIFY_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_DEVICE_PNP_EVENT PnPEvent,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength);
typedef VOID (NTAPI *W_MINIPORT_SHUTDOWN_HANDLER)(IN PVOID ShutdownContext);
typedef VOID (NTAPI *ADAPTER_SHUTDOWN_HANDLER)(IN PVOID ShutdownContext);

typedef struct _NDIS_MINIPORT_INTERRUPT {
    PKINTERRUPT                InterruptObject;
    KSPIN_LOCK                 DpcCountLock;
    PVOID                      Reserved;
    W_ISR_HANDLER              MiniportIsr;
    W_HANDLE_INTERRUPT_HANDLER MiniportDpc;
    KDPC                       InterruptDpc;
    PVOID                      Miniport;
    UCHAR                      DpcCount;
    BOOLEAN                    Filler1;
    KEVENT                     DpcsCompletedEvent;
    BOOLEAN                    SharedInterrupt;
    BOOLEAN                    IsrRequested;
} NDIS_MINIPORT_INTERRUPT, *PNDIS_MINIPORT_INTERRUPT;

/* NDIS 5.0 / 5.1 Miniport Characteristics (exact WDK 3790 layout) */
typedef struct _NDIS50_MINIPORT_CHARACTERISTICS {
    UCHAR                       MajorNdisVersion;
    UCHAR                       MinorNdisVersion;
    USHORT                      Filler;
    UINT                        Reserved;
    W_CHECK_FOR_HANG_HANDLER    CheckForHangHandler;
    W_DISABLE_INTERRUPT_HANDLER DisableInterruptHandler;
    W_ENABLE_INTERRUPT_HANDLER  EnableInterruptHandler;
    W_HALT_HANDLER              HaltHandler;
    W_HANDLE_INTERRUPT_HANDLER  HandleInterruptHandler;
    W_INITIALIZE_HANDLER        InitializeHandler;
    W_ISR_HANDLER               ISRHandler;
    W_QUERY_INFORMATION_HANDLER QueryInformationHandler;
    W_RECONFIGURE_HANDLER       ReconfigureHandler;
    W_RESET_HANDLER             ResetHandler;
    W_SEND_HANDLER              SendHandler;
    W_SET_INFORMATION_HANDLER   SetInformationHandler;
    W_TRANSFER_DATA_HANDLER     TransferDataHandler;
    W_RETURN_PACKET_HANDLER     ReturnPacketHandler;
    W_SEND_PACKETS_HANDLER      SendPacketsHandler;
    W_ALLOCATE_COMPLETE_HANDLER AllocateCompleteHandler;
    PVOID                       CoCreateVcHandler;
    PVOID                       CoDeleteVcHandler;
    PVOID                       CoActivateVcHandler;
    PVOID                       CoDeactivateVcHandler;
    PVOID                       CoSendPacketsHandler;
    PVOID                       CoRequestHandler;
} NDIS50_MINIPORT_CHARACTERISTICS, *PNDIS50_MINIPORT_CHARACTERISTICS;

typedef struct _NDIS51_MINIPORT_CHARACTERISTICS {
    NDIS50_MINIPORT_CHARACTERISTICS Ndis50;
    W_CANCEL_SEND_PACKETS_HANDLER   CancelSendPacketsHandler;
    W_PNP_EVENT_NOTIFY_HANDLER      PnPEventNotifyHandler;
    W_MINIPORT_SHUTDOWN_HANDLER     AdapterShutdownHandler;
    PVOID                           Reserved1;
    PVOID                           Reserved2;
    PVOID                           Reserved3;
    PVOID                           Reserved4;
} NDIS51_MINIPORT_CHARACTERISTICS, *PNDIS51_MINIPORT_CHARACTERISTICS;

/* Resource list passed by NdisMQueryAdapterResources */
typedef CM_PARTIAL_RESOURCE_LIST NDIS_RESOURCE_LIST, *PNDIS_RESOURCE_LIST;

/* Packet indication handler signature in NDIS_MINIPORT_BLOCK (WDK 3790):
 * x64 offset 0x1B0, x86 offset 0x0E8 (verified against WDK 3790 & NT 5.x). */
typedef VOID (NTAPI *GXP_PACKET_INDICATE_HANDLER)(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN PPNDIS_PACKET ReceivePackets,
    IN UINT NumberOfPackets);

#if defined(_AMD64_) || defined(__x86_64__)
#define GXP_NDIS_PKT_IND_OFFSET 0x1B0u
typedef char gxp_ndis_chk_c50[(sizeof(NDIS50_MINIPORT_CHARACTERISTICS) == 184u) ? 1 : -1];
typedef char gxp_ndis_chk_c51[(sizeof(NDIS51_MINIPORT_CHARACTERISTICS) == 240u) ? 1 : -1];
typedef char gxp_ndis_chk_intr[(sizeof(NDIS_MINIPORT_INTERRUPT) == 152u) ? 1 : -1];
typedef char gxp_ndis_chk_spin[(sizeof(NDIS_SPIN_LOCK) == 16u) ? 1 : -1];
typedef char gxp_ndis_chk_ppriv[(sizeof(NDIS_PACKET_PRIVATE) == 48u) ? 1 : -1];
typedef char gxp_ndis_chk_ooboff[(__builtin_offsetof(NDIS_PACKET, Private.NdisPacketOobOffset) == 42u) ? 1 : -1];
typedef char gxp_ndis_chk_oobstat[(__builtin_offsetof(NDIS_PACKET_OOB_DATA, Status) == 32u) ? 1 : -1];
#else
#define GXP_NDIS_PKT_IND_OFFSET 0x0E8u
typedef char gxp_ndis_chk_c50[(sizeof(NDIS50_MINIPORT_CHARACTERISTICS) == 96u) ? 1 : -1];
typedef char gxp_ndis_chk_c51[(sizeof(NDIS51_MINIPORT_CHARACTERISTICS) == 124u) ? 1 : -1];
typedef char gxp_ndis_chk_intr[(sizeof(NDIS_MINIPORT_INTERRUPT) == 80u) ? 1 : -1];
typedef char gxp_ndis_chk_spin[(sizeof(NDIS_SPIN_LOCK) == 8u) ? 1 : -1];
typedef char gxp_ndis_chk_ppriv[(sizeof(NDIS_PACKET_PRIVATE) == 32u) ? 1 : -1];
typedef char gxp_ndis_chk_ooboff[(__builtin_offsetof(NDIS_PACKET, Private.NdisPacketOobOffset) == 30u) ? 1 : -1];
typedef char gxp_ndis_chk_oobstat[(__builtin_offsetof(NDIS_PACKET_OOB_DATA, Status) == 28u) ? 1 : -1];
#endif

static inline PNDIS_PACKET_OOB_DATA
gxp_ndis_oob(PNDIS_PACKET pkt)
{
    return (PNDIS_PACKET_OOB_DATA)((PUCHAR)pkt + pkt->Private.NdisPacketOobOffset);
}

static inline VOID
gxp_ndis_indicate_receive_packet(NDIS_HANDLE handle, PPNDIS_PACKET pkts, UINT count)
{
    GXP_PACKET_INDICATE_HANDLER fn = *(GXP_PACKET_INDICATE_HANDLER const *)(
        (const UCHAR *)handle + GXP_NDIS_PKT_IND_OFFSET);
    fn(handle, pkts, count);
}

static inline VOID
gxp_ndis_chain_buffer_at_front(PNDIS_PACKET pkt, PNDIS_BUFFER buf)
{
    buf->Next = pkt->Private.Head;
    if (pkt->Private.Head == NULL) {
        pkt->Private.Tail = buf;
    }
    pkt->Private.Head = buf;
    pkt->Private.ValidCounts = FALSE;
}

static inline VOID
gxp_ndis_reinit_packet(PNDIS_PACKET pkt)
{
    pkt->Private.Head = NULL;
    pkt->Private.Tail = NULL;
    pkt->Private.ValidCounts = FALSE;
    pkt->Private.NdisPacketFlags = 0u;
}

/* Direct NT 5.0 / 5.1 / 5.2 NDIS.SYS function imports */
NDISAPI VOID NTAPI NdisInitializeWrapper(
    OUT PNDIS_HANDLE NdisWrapperHandle,
    IN PVOID SystemSpecific1,
    IN PVOID SystemSpecific2,
    IN PVOID SystemSpecific3);

NDISAPI VOID NTAPI NdisTerminateWrapper(
    IN NDIS_HANDLE NdisWrapperHandle,
    IN PVOID SystemSpecific);

NDISAPI NDIS_STATUS NTAPI NdisMRegisterMiniport(
    IN NDIS_HANDLE NdisWrapperHandle,
    IN PVOID MiniportCharacteristics,
    IN UINT CharacteristicsLength);

NDISAPI VOID NTAPI NdisMSetAttributesEx(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN NDIS_HANDLE MiniportAdapterContext,
    IN UINT CheckForHangTimeInSeconds OPTIONAL,
    IN ULONG AttributeFlags,
    IN NDIS_INTERFACE_TYPE AdapterType);

NDISAPI ULONG NTAPI NdisReadPciSlotInformation(
    IN NDIS_HANDLE NdisAdapterHandle,
    IN ULONG SlotNumber,
    IN ULONG Offset,
    IN PVOID Buffer,
    IN ULONG Length);

NDISAPI VOID NTAPI NdisMQueryAdapterResources(
    OUT PNDIS_STATUS Status,
    IN NDIS_HANDLE WrapperConfigurationContext,
    OUT PNDIS_RESOURCE_LIST ResourceList,
    IN OUT PUINT BufferSize);

NDISAPI NDIS_STATUS NTAPI NdisMRegisterIoPortRange(
    OUT PVOID *PortOffset,
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN UINT InitialPort,
    IN UINT NumberOfPorts);

NDISAPI VOID NTAPI NdisMDeregisterIoPortRange(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN UINT InitialPort,
    IN UINT NumberOfPorts,
    IN PVOID PortOffset);

NDISAPI NDIS_STATUS NTAPI NdisMMapIoSpace(
    OUT PVOID *VirtualAddress,
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN NDIS_PHYSICAL_ADDRESS PhysicalAddress,
    IN UINT Length);

NDISAPI VOID NTAPI NdisMUnmapIoSpace(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN PVOID VirtualAddress,
    IN UINT Length);

NDISAPI NDIS_STATUS NTAPI NdisMAllocateMapRegisters(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN UINT DmaChannel,
    IN NDIS_DMA_SIZE DmaSize,
    IN ULONG PhysicalMapRegistersNeeded,
    IN ULONG MaximumPhysicalMapping);

NDISAPI VOID NTAPI NdisMFreeMapRegisters(
    IN NDIS_HANDLE MiniportAdapterHandle);

NDISAPI VOID NTAPI NdisMAllocateSharedMemory(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN ULONG Length,
    IN BOOLEAN Cached,
    OUT PVOID *VirtualAddress,
    OUT PNDIS_PHYSICAL_ADDRESS PhysicalAddress);

NDISAPI VOID NTAPI NdisMFreeSharedMemory(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN ULONG Length,
    IN BOOLEAN Cached,
    IN PVOID VirtualAddress,
    IN NDIS_PHYSICAL_ADDRESS PhysicalAddress);

NDISAPI NDIS_STATUS NTAPI NdisMRegisterInterrupt(
    OUT PNDIS_MINIPORT_INTERRUPT Interrupt,
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN UINT InterruptVector,
    IN UINT InterruptLevel,
    IN BOOLEAN RequestIsr,
    IN BOOLEAN SharedInterrupt,
    IN NDIS_INTERRUPT_MODE InterruptMode);

NDISAPI VOID NTAPI NdisMDeregisterInterrupt(
    IN PNDIS_MINIPORT_INTERRUPT Interrupt);

NDISAPI VOID NTAPI NdisMRegisterAdapterShutdownHandler(
    IN NDIS_HANDLE MiniportHandle,
    IN PVOID ShutdownContext,
    IN ADAPTER_SHUTDOWN_HANDLER ShutdownHandler);

NDISAPI VOID NTAPI NdisMDeregisterAdapterShutdownHandler(
    IN NDIS_HANDLE MiniportHandle);

NDISAPI NDIS_STATUS NTAPI NdisAllocateMemoryWithTag(
    OUT PVOID *VirtualAddress,
    IN UINT Length,
    IN ULONG Tag);

NDISAPI VOID NTAPI NdisFreeMemory(
    IN PVOID VirtualAddress,
    IN UINT Length,
    IN UINT MemoryFlags);

NDISAPI VOID NTAPI NdisAllocatePacketPool(
    OUT PNDIS_STATUS Status,
    OUT PNDIS_HANDLE PoolHandle,
    IN UINT NumberOfDescriptors,
    IN UINT ProtocolReservedLength);

NDISAPI VOID NTAPI NdisFreePacketPool(
    IN NDIS_HANDLE PoolHandle);

NDISAPI VOID NTAPI NdisAllocatePacket(
    OUT PNDIS_STATUS Status,
    OUT PNDIS_PACKET *Packet,
    IN NDIS_HANDLE PoolHandle);

NDISAPI VOID NTAPI NdisFreePacket(
    IN PNDIS_PACKET Packet);

NDISAPI VOID NTAPI NdisAllocateBufferPool(
    OUT PNDIS_STATUS Status,
    OUT PNDIS_HANDLE PoolHandle,
    IN UINT NumberOfDescriptors);

NDISAPI VOID NTAPI NdisFreeBufferPool(
    IN NDIS_HANDLE PoolHandle);

NDISAPI VOID NTAPI NdisAllocateBuffer(
    OUT PNDIS_STATUS Status,
    OUT PNDIS_BUFFER *Buffer,
    IN NDIS_HANDLE PoolHandle,
    IN PVOID VirtualAddress,
    IN UINT Length);

NDISAPI VOID NTAPI NdisFreeBuffer(
    IN PNDIS_BUFFER Buffer);

NDISAPI VOID NTAPI NdisQueryBufferSafe(
    IN PNDIS_BUFFER Buffer,
    OUT PVOID *VirtualAddress OPTIONAL,
    OUT PUINT Length,
    IN UINT Priority);

NDISAPI VOID NTAPI NdisAllocateSpinLock(IN PNDIS_SPIN_LOCK SpinLock);
NDISAPI VOID NTAPI NdisFreeSpinLock(IN PNDIS_SPIN_LOCK SpinLock);
NDISAPI VOID NTAPI NdisAcquireSpinLock(IN PNDIS_SPIN_LOCK SpinLock);
NDISAPI VOID NTAPI NdisReleaseSpinLock(IN PNDIS_SPIN_LOCK SpinLock);
NDISAPI VOID NTAPI NdisDprAcquireSpinLock(IN PNDIS_SPIN_LOCK SpinLock);
NDISAPI VOID NTAPI NdisDprReleaseSpinLock(IN PNDIS_SPIN_LOCK SpinLock);

NDISAPI VOID NTAPI NdisOpenConfiguration(
    OUT PNDIS_STATUS Status,
    OUT PNDIS_HANDLE ConfigurationHandle,
    IN NDIS_HANDLE WrapperConfigurationContext);

NDISAPI VOID NTAPI NdisCloseConfiguration(
    IN NDIS_HANDLE ConfigurationHandle);

NDISAPI VOID NTAPI NdisReadNetworkAddress(
    OUT PNDIS_STATUS Status,
    OUT PVOID *NetworkAddress,
    OUT PUINT NetworkAddressLength,
    IN NDIS_HANDLE ConfigurationHandle);

NDISAPI VOID NTAPI NdisMSendComplete(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN PNDIS_PACKET Packet,
    IN NDIS_STATUS Status);

NDISAPI VOID NTAPI NdisMIndicateStatus(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN NDIS_STATUS GeneralStatus,
    IN PVOID StatusBuffer,
    IN UINT StatusBufferSize);

NDISAPI VOID NTAPI NdisMIndicateStatusComplete(
    IN NDIS_HANDLE MiniportAdapterHandle);

NDISAPI VOID NTAPI NdisMResetComplete(
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN NDIS_STATUS Status,
    IN BOOLEAN AddressingReset);

#endif /* GLASSXP_NDIS5_ABI_H */
