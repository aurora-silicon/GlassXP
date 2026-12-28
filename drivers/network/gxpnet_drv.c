/*
 * GlassXP Shared NDIS 5.1 / 5.0 Deserialized Ethernet Miniport Driver (gxpnet.sys)
 *
 * Primary target: Windows XP Professional x64 Edition SP2 (NT 5.2 AMD64, NDIS 5.1)
 * Regression target: Windows XP SP3 x86 (NDIS 5.1) & Windows 2000 SP4 x86 (NDIS 5.0)
 *
 * Drives both AuroraCsm virtual PCI Ethernet controllers at slot 00:03.0 from
 * one shared C source file:
 *   1. AMD PCnet-PCI (PCI\VEN_1022&DEV_2000, Am79C970): 32-bit DWIO BAR0 I/O,
 *      SWSTYLE=2 (SSIZE32) 28-byte Init Block, 16-byte TX/RX rings, 32-bit DMA,
 *      LADRF 64-bit multicast hash, BCR4 LEDOUT MediaSense, IEEE 802.3 FCS strip.
 *   2. Intel 82540EM PRO/1000 MT (PCI\VEN_8086&DEV_100E): 128 KiB MMIO BAR0,
 *      RAL0/RAH0 + EERD MAC, 16-byte legacy TX/RX rings (64-bit address fields),
 *      MTA 12-bit multicast hash, STATUS.LU MediaSense, RCTL.SECRC FCS strip.
 *
 * Safety & ABI invariants:
 * - Verifies exact PCI VEN/DEV + class 02/00 + Type 0 before touching hardware.
 * - Imports strictly NT 5.x baseline NDIS.SYS (+ HAL.DLL KeStallExecutionProcessor)
 *   exports; zero CRT, zero user-mode DLLs, zero NDIS 6.x Vista+ APIs, zero FPU/SSE.
 * - Pre-allocated contiguous shared DMA memory block (zero allocations on TX/RX).
 * - PCnet strictly enforces 32-bit physical DMA (< 4 GiB) before programming rings.
 * - Shared PCI IRQ safe: MiniportISR returns InterruptRecognized=FALSE on foreign IRQs.
 * - Clean stop/mask/teardown on halt, shutdown, reset, and every init failure path.
 */
#include "ndis5_abi.h"

#define GXPNET_TAG             0x4E505847u /* 'GXPN' */
#define GXPNET_ETH_HDR_LEN     14u
#define GXPNET_ETH_MIN_FRAME   60u
#define GXPNET_ETH_MAX_FRAME   1514u
#define GXPNET_ETH_MTU         1500u
#define GXPNET_MAX_MCAST       64u

#define GXPNET_PCI_VEN_AMD     0x1022u
#define GXPNET_PCI_DEV_PCNET   0x2000u
#define GXPNET_PCI_VEN_INTEL   0x8086u
#define GXPNET_PCI_DEV_E1000   0x100Eu

#define GXPNET_NIC_PCNET       1u
#define GXPNET_NIC_E1000       2u

/* Contiguous shared DMA block layout (132 KiB, 16-byte / 4 KiB aligned). */
#define GXPNET_RING_LEN        32u
#define GXPNET_RING_MASK       (GXPNET_RING_LEN - 1u)
#define GXPNET_RING_LOG2       5u
#define GXPNET_BUF_STRIDE      2048u
#define GXPNET_PCNET_RX_CAP    1536u

#define GXPNET_OFF_INITBLK     0x00000u
#define GXPNET_OFF_RXRING      0x00100u
#define GXPNET_OFF_TXRING      0x00300u
#define GXPNET_OFF_RXBUFS      0x01000u
#define GXPNET_OFF_TXBUFS      (GXPNET_OFF_RXBUFS + GXPNET_RING_LEN * GXPNET_BUF_STRIDE)
#define GXPNET_DMA_TOTAL       (GXPNET_OFF_TXBUFS + GXPNET_RING_LEN * GXPNET_BUF_STRIDE)

/* AMD PCnet-PCI DWIO I/O offsets and CSR/BCR bits */
#define PCNET_DWIO_RDP         0x10u
#define PCNET_DWIO_RAP         0x14u
#define PCNET_DWIO_RST         0x18u
#define PCNET_DWIO_BDP         0x1Cu
#define PCNET_WIO_RST          0x14u

#define PCNET_CSR0_INIT        0x0001u
#define PCNET_CSR0_STRT        0x0002u
#define PCNET_CSR0_STOP        0x0004u
#define PCNET_CSR0_TDMD        0x0008u
#define PCNET_CSR0_INEA        0x0040u
#define PCNET_CSR0_INTR        0x0080u
#define PCNET_CSR0_IDON        0x0100u
#define PCNET_CSR0_TINT        0x0200u
#define PCNET_CSR0_RINT        0x0400u
#define PCNET_CSR0_MERR        0x0800u
#define PCNET_CSR0_MISS        0x1000u
#define PCNET_CSR0_W1C         0x7F00u
#define PCNET_CSR3_IDONM       0x0100u
#define PCNET_MODE_DRCVBC      0x4000u
#define PCNET_MODE_PROM        0x8000u

/* Intel 82540EM MMIO register offsets and bits */
#define E1000_REG_CTRL         0x0000u
#define E1000_REG_STATUS       0x0008u
#define E1000_REG_EERD         0x0014u
#define E1000_REG_ICR          0x00C0u
#define E1000_REG_IMS          0x00D0u
#define E1000_REG_IMC          0x00D8u
#define E1000_REG_RCTL         0x0100u
#define E1000_REG_TCTL         0x0400u
#define E1000_REG_TIPG         0x0410u
#define E1000_REG_RDBAL        0x2800u
#define E1000_REG_RDBAH        0x2804u
#define E1000_REG_RDLEN        0x2808u
#define E1000_REG_RDH          0x2810u
#define E1000_REG_RDT          0x2818u
#define E1000_REG_TDBAL        0x3800u
#define E1000_REG_TDBAH        0x3804u
#define E1000_REG_TDLEN        0x3808u
#define E1000_REG_TDH          0x3810u
#define E1000_REG_TDT          0x3818u
#define E1000_REG_MTA_BASE     0x5200u
#define E1000_REG_RAL0         0x5400u
#define E1000_REG_RAH0         0x5404u

#define E1000_CTRL_FD          (1u << 0)
#define E1000_CTRL_ASDE        (1u << 5)
#define E1000_CTRL_SLU         (1u << 6)
#define E1000_CTRL_SPEED_1K    (2u << 8)
#define E1000_CTRL_RST         (1u << 26)
#define E1000_STATUS_LU        (1u << 1)
#define E1000_EERD_START       (1u << 0)
#define E1000_EERD_DONE        (1u << 4)
#define E1000_ICR_TXDW         (1u << 0)
#define E1000_ICR_LSC          (1u << 2)
#define E1000_ICR_RXDMT0       (1u << 4)
#define E1000_ICR_RXO          (1u << 6)
#define E1000_ICR_RXT0         (1u << 7)
#define E1000_IMS_MASK         (E1000_ICR_TXDW | E1000_ICR_LSC | E1000_ICR_RXDMT0 | E1000_ICR_RXO | E1000_ICR_RXT0)
#define E1000_RCTL_EN          (1u << 1)
#define E1000_RCTL_UPE         (1u << 3)
#define E1000_RCTL_MPE         (1u << 4)
#define E1000_RCTL_BAM         (1u << 15)
#define E1000_RCTL_SECRC       (1u << 26)
#define E1000_TCTL_EN          (1u << 1)
#define E1000_TCTL_PSP         (1u << 3)
#define E1000_TCTL_CT_SHIFT    4u
#define E1000_TCTL_COLD_SHIFT  12u

/* Standard 64-byte PCI Type 0 configuration header */
typedef struct _GXPNET_PCI_HDR {
    USHORT VendorID;
    USHORT DeviceID;
    USHORT Command;
    USHORT Status;
    UCHAR  RevisionID;
    UCHAR  ProgIf;
    UCHAR  SubClass;
    UCHAR  BaseClass;
    UCHAR  CacheLineSize;
    UCHAR  LatencyTimer;
    UCHAR  HeaderType;
    UCHAR  BIST;
    ULONG  Bar[6];
    ULONG  CIS;
    USHORT SubVendorID;
    USHORT SubSystemID;
    ULONG  ROMBase;
    UCHAR  CapPtr;
    UCHAR  Res1[3];
    ULONG  Res2;
    UCHAR  IntLine;
    UCHAR  IntPin;
    UCHAR  MinGrant;
    UCHAR  MaxLatency;
} GXPNET_PCI_HDR;
typedef char gxpnet_chk_pci[(sizeof(GXPNET_PCI_HDR) == 64u) ? 1 : -1];

/* PCnet 32-bit SWSTYLE=2 Init Block (28 bytes) and 16-byte TX/RX descriptor */
typedef struct _PCNET_INIT_BLK32 {
    USHORT Mode;
    UCHAR  Rlen;
    UCHAR  Tlen;
    UCHAR  Padr[6];
    USHORT Reserved;
    UCHAR  Ladrf[8];
    ULONG  Rdra;
    ULONG  Tdra;
} PCNET_INIT_BLK32;
typedef char gxpnet_chk_pcnet_ib[(sizeof(PCNET_INIT_BLK32) == 28u) ? 1 : -1];

typedef struct _PCNET_DESC32 {
    ULONG Addr;
    ULONG Status;
    ULONG Misc;
    ULONG Reserved;
} PCNET_DESC32;
typedef char gxpnet_chk_pcnet_desc[(sizeof(PCNET_DESC32) == 16u) ? 1 : -1];

/* Intel 82540EM 16-byte legacy RX and TX descriptors */
typedef struct _E1000_RX_DESC {
    ULONGLONG BufferAddr;
    USHORT    Length;
    USHORT    Checksum;
    UCHAR     Status;
    UCHAR     Errors;
    USHORT    Special;
} E1000_RX_DESC;
typedef char gxpnet_chk_e1000_rx[(sizeof(E1000_RX_DESC) == 16u) ? 1 : -1];

typedef struct _E1000_TX_DESC {
    ULONGLONG BufferAddr;
    USHORT    Length;
    UCHAR     Cso;
    UCHAR     Cmd;
    UCHAR     Status;
    UCHAR     Css;
    USHORT    Special;
} E1000_TX_DESC;
typedef char gxpnet_chk_e1000_tx[(sizeof(E1000_TX_DESC) == 16u) ? 1 : -1];

typedef struct _GXPNET_ADAPTER {
    NDIS_HANDLE             AdapterHandle;
    ULONG                   NicKind;        /* GXPNET_NIC_PCNET or GXPNET_NIC_E1000 */
    USHORT                  VendorID;
    USHORT                  DeviceID;

    /* Hardware resources */
    PVOID                   IoPortBase;
    UINT                    IoPortStart;
    UINT                    IoPortLen;
    BOOLEAN                 IoRegistered;

    PUCHAR                  MmioBase;
    UINT                    MmioLen;
    BOOLEAN                 MmioMapped;

    NDIS_MINIPORT_INTERRUPT Interrupt;
    UINT                    IrqVector;
    UINT                    IrqLevel;
    BOOLEAN                 IrqRegistered;
    BOOLEAN                 MapRegsAllocated;
    BOOLEAN                 ShutdownRegistered;
    BOOLEAN                 Halting;

    /* Contiguous shared DMA memory */
    PUCHAR                  DmaVirt;
    NDIS_PHYSICAL_ADDRESS   DmaPhys;

    /* Ring cursors */
    ULONG                   RxCons;
    ULONG                   TxProd;
    ULONG                   TxCons;
    ULONG                   TxInFlight;
    PNDIS_PACKET            TxPackets[GXPNET_RING_LEN];

    /* Pre-allocated NDIS receive descriptors */
    NDIS_HANDLE             RxPktPool;
    NDIS_HANDLE             RxBufPool;
    PNDIS_PACKET            RxPkt;
    PNDIS_BUFFER            RxBuf;
    UCHAR                   RxScratch[GXPNET_BUF_STRIDE];

    /* Synchronization & state */
    NDIS_SPIN_LOCK          Lock;
    UCHAR                   PermMac[6];
    UCHAR                   CurrMac[6];
    ULONG                   PacketFilter;
    ULONG                   Lookahead;
    ULONG                   McastCount;
    UCHAR                   McastList[GXPNET_MAX_MCAST][6];
    BOOLEAN                 LinkUp;
    BOOLEAN                 MediaIndicated;

    /* Statistics */
    ULONG                   TxOk;
    ULONG                   RxOk;
    ULONG                   TxErr;
    ULONG                   RxErr;
    ULONG                   RxNoBuf;
} GXPNET_ADAPTER, *PGXPNET_ADAPTER;

static BOOLEAN g_GxpNetNdis51 = TRUE;

static const NDIS_OID g_GxpNetSupportedOids[] = {
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_LINK_SPEED,
    OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_XMIT_ERROR,
    OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER,
    OID_802_3_PERMANENT_ADDRESS,
    OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE,
    OID_802_3_RCV_ERROR_ALIGNMENT,
    OID_802_3_XMIT_ONE_COLLISION,
    OID_802_3_XMIT_MORE_COLLISIONS
};

/* Freestanding byte zero/copy helpers (avoid accidental CRT/ntoskrnl calls) */
static VOID
gxp_zero(PVOID dst, ULONG len)
{
    volatile UCHAR *p = (volatile UCHAR *)dst;
    while (len > 0u) {
        *p++ = 0u;
        --len;
    }
}

static VOID
gxp_copy(PVOID dst, const VOID *src, ULONG len)
{
    UCHAR *d = (UCHAR *)dst;
    const UCHAR *s = (const UCHAR *)src;
    while (len > 0u) {
        *d++ = *s++;
        --len;
    }
}

static VOID
gxp_barrier(VOID)
{
    __asm__ __volatile__("" ::: "memory");
}

static BOOLEAN
gxp_mac_valid(const UCHAR mac[6])
{
    ULONG i;
    if ((mac[0] & 0x01u) != 0u) {
        return FALSE;
    }
    for (i = 0u; i < 6u; ++i) {
        if (mac[i] != 0u) {
            return TRUE;
        }
    }
    return FALSE;
}

/* ------------------------------------------------------------------------- */
/* AMD PCnet-PCI (1022:2000) hardware primitives                             */
/* ------------------------------------------------------------------------- */

static ULONG
pcnet_in32(PGXPNET_ADAPTER a, ULONG off)
{
    return READ_PORT_ULONG((PULONG)((PUCHAR)a->IoPortBase + off));
}

static VOID
pcnet_out32(PGXPNET_ADAPTER a, ULONG off, ULONG val)
{
    WRITE_PORT_ULONG((PULONG)((PUCHAR)a->IoPortBase + off), val);
}

static UCHAR
pcnet_in8(PGXPNET_ADAPTER a, ULONG off)
{
    return READ_PORT_UCHAR((PUCHAR)a->IoPortBase + off);
}

static ULONG
pcnet_rd_csr(PGXPNET_ADAPTER a, ULONG reg)
{
    pcnet_out32(a, PCNET_DWIO_RAP, reg & 0x7Fu);
    return pcnet_in32(a, PCNET_DWIO_RDP) & 0xFFFFu;
}

static VOID
pcnet_wr_csr(PGXPNET_ADAPTER a, ULONG reg, ULONG val)
{
    pcnet_out32(a, PCNET_DWIO_RAP, reg & 0x7Fu);
    pcnet_out32(a, PCNET_DWIO_RDP, val & 0xFFFFu);
}

static ULONG
pcnet_rd_bcr(PGXPNET_ADAPTER a, ULONG reg)
{
    pcnet_out32(a, PCNET_DWIO_RAP, reg & 0x1Fu);
    return pcnet_in32(a, PCNET_DWIO_BDP) & 0xFFFFu;
}

static VOID
pcnet_wr_bcr(PGXPNET_ADAPTER a, ULONG reg, ULONG val)
{
    pcnet_out32(a, PCNET_DWIO_RAP, reg & 0x1Fu);
    pcnet_out32(a, PCNET_DWIO_BDP, val & 0xFFFFu);
}

static ULONG
pcnet_ladrf_hash(const UCHAR addr[6])
{
    ULONG crc = 0xFFFFFFFFu;
    ULONG i, b;
    for (i = 0u; i < 6u; ++i) {
        UCHAR byte = addr[i];
        for (b = 0u; b < 8u; ++b) {
            ULONG bit = ((crc >> 31) ^ (ULONG)(byte & 1u)) & 1u;
            crc <<= 1;
            if (bit != 0u) {
                crc ^= 0x04C11DB7u;
            }
            byte >>= 1;
        }
    }
    return (crc >> 26) & 0x3Fu;
}

static VOID
pcnet_build_ladrf(PGXPNET_ADAPTER a, UCHAR ladrf[8])
{
    ULONG i;
    if ((a->PacketFilter & (NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_PROMISCUOUS)) != 0u) {
        for (i = 0u; i < 8u; ++i) {
            ladrf[i] = 0xFFu;
        }
        return;
    }
    gxp_zero(ladrf, 8u);
    if ((a->PacketFilter & NDIS_PACKET_TYPE_MULTICAST) != 0u) {
        for (i = 0u; i < a->McastCount && i < GXPNET_MAX_MCAST; ++i) {
            ULONG h = pcnet_ladrf_hash(a->McastList[i]);
            ladrf[h >> 3] |= (UCHAR)(1u << (h & 7u));
        }
    }
}

static USHORT
pcnet_mode_word(PGXPNET_ADAPTER a)
{
    USHORT mode = 0u;
    if ((a->PacketFilter & NDIS_PACKET_TYPE_PROMISCUOUS) != 0u) {
        mode |= PCNET_MODE_PROM;
    }
    if ((a->PacketFilter & (NDIS_PACKET_TYPE_BROADCAST | NDIS_PACKET_TYPE_PROMISCUOUS)) == 0u) {
        mode |= PCNET_MODE_DRCVBC;
    }
    return mode;
}

static VOID
pcnet_hw_stop(PGXPNET_ADAPTER a)
{
    if (!a->IoRegistered) {
        return;
    }
    pcnet_wr_csr(a, 0u, PCNET_CSR0_STOP);
}

static BOOLEAN
pcnet_hw_link(PGXPNET_ADAPTER a)
{
    return (pcnet_rd_bcr(a, 4u) & 0x8000u) != 0u;
}

static VOID
pcnet_apply_filter(PGXPNET_ADAPTER a)
{
    UCHAR ladrf[8];
    USHORT w;
    pcnet_build_ladrf(a, ladrf);
    w = (USHORT)((USHORT)ladrf[0] | ((USHORT)ladrf[1] << 8)); pcnet_wr_csr(a, 8u, w);
    w = (USHORT)((USHORT)ladrf[2] | ((USHORT)ladrf[3] << 8)); pcnet_wr_csr(a, 9u, w);
    w = (USHORT)((USHORT)ladrf[4] | ((USHORT)ladrf[5] << 8)); pcnet_wr_csr(a, 10u, w);
    w = (USHORT)((USHORT)ladrf[6] | ((USHORT)ladrf[7] << 8)); pcnet_wr_csr(a, 11u, w);
    pcnet_wr_csr(a, 15u, pcnet_mode_word(a));
}

static BOOLEAN
pcnet_hw_start(PGXPNET_ADAPTER a)
{
    PCNET_INIT_BLK32 *ib;
    PCNET_DESC32 *rx;
    PCNET_DESC32 *tx;
    ULONG basePhys;
    ULONG i;

    /* Enforce 32-bit physical DMA ceiling required by PCnet SWSTYLE=2 */
    if (a->DmaPhys.HighPart != 0 ||
        (ULONGLONG)a->DmaPhys.LowPart + (ULONGLONG)GXPNET_DMA_TOTAL > 0xFFFFFFFFULL) {
        return FALSE;
    }
    basePhys = a->DmaPhys.LowPart;

    /* Reset via both WIO and DWIO reset ports, then enter 32-bit DWIO mode */
    (void)READ_PORT_USHORT((PUSHORT)((PUCHAR)a->IoPortBase + PCNET_WIO_RST));
    (void)pcnet_in32(a, PCNET_DWIO_RST);
    KeStallExecutionProcessor(10u);
    pcnet_out32(a, PCNET_DWIO_RDP, 0u);

    /* Configure SWSTYLE=2 (32-bit PCI descriptors & Init Block) and link LED */
    pcnet_wr_bcr(a, 20u, 0x0002u);
    pcnet_wr_bcr(a, 4u, 0x00C0u);
    pcnet_wr_csr(a, 4u, 0x0915u);
    pcnet_wr_csr(a, 3u, PCNET_CSR3_IDONM);

    /* Initialize RX/TX descriptor rings */
    rx = (PCNET_DESC32 *)(a->DmaVirt + GXPNET_OFF_RXRING);
    tx = (PCNET_DESC32 *)(a->DmaVirt + GXPNET_OFF_TXRING);
    gxp_zero(rx, GXPNET_RING_LEN * (ULONG)sizeof(PCNET_DESC32));
    gxp_zero(tx, GXPNET_RING_LEN * (ULONG)sizeof(PCNET_DESC32));

    for (i = 0u; i < GXPNET_RING_LEN; ++i) {
        rx[i].Addr = basePhys + GXPNET_OFF_RXBUFS + i * GXPNET_BUF_STRIDE;
        rx[i].Misc = 0u;
        rx[i].Reserved = 0u;
        rx[i].Status = 0x8000F000u | ((ULONG)(-(LONG)GXPNET_PCNET_RX_CAP) & 0x0FFFu);
    }

    /* Populate 28-byte 32-bit Init Block */
    ib = (PCNET_INIT_BLK32 *)(a->DmaVirt + GXPNET_OFF_INITBLK);
    gxp_zero(ib, (ULONG)sizeof(*ib));
    ib->Mode = pcnet_mode_word(a);
    ib->Rlen = (UCHAR)(GXPNET_RING_LOG2 << 4);
    ib->Tlen = (UCHAR)(GXPNET_RING_LOG2 << 4);
    gxp_copy(ib->Padr, a->CurrMac, 6u);
    pcnet_build_ladrf(a, ib->Ladrf);
    ib->Rdra = basePhys + GXPNET_OFF_RXRING;
    ib->Tdra = basePhys + GXPNET_OFF_TXRING;

    a->RxCons = 0u;
    a->TxProd = 0u;
    a->TxCons = 0u;
    a->TxInFlight = 0u;
    gxp_barrier();

    pcnet_wr_csr(a, 1u, (basePhys + GXPNET_OFF_INITBLK) & 0xFFFFu);
    pcnet_wr_csr(a, 2u, (basePhys + GXPNET_OFF_INITBLK) >> 16);
    pcnet_wr_csr(a, 0u, PCNET_CSR0_INIT);

    for (i = 0u; i < 2000u; ++i) {
        if ((pcnet_rd_csr(a, 0u) & PCNET_CSR0_IDON) != 0u) {
            break;
        }
        KeStallExecutionProcessor(10u);
    }
    if ((pcnet_rd_csr(a, 0u) & PCNET_CSR0_IDON) == 0u) {
        pcnet_hw_stop(a);
        return FALSE;
    }

    /* Clear IDON, start TX/RX engines, and enable interrupts */
    pcnet_wr_csr(a, 0u, PCNET_CSR0_IDON | PCNET_CSR0_INEA | PCNET_CSR0_STRT);
    return TRUE;
}

/* ------------------------------------------------------------------------- */
/* Intel 82540EM (8086:100E) hardware primitives                             */
/* ------------------------------------------------------------------------- */

static ULONG
e1000_rd32(PGXPNET_ADAPTER a, ULONG reg)
{
    return *(volatile ULONG *)(a->MmioBase + reg);
}

static VOID
e1000_wr32(PGXPNET_ADAPTER a, ULONG reg, ULONG val)
{
    *(volatile ULONG *)(a->MmioBase + reg) = val;
}

static BOOLEAN
e1000_read_eeprom_word(PGXPNET_ADAPTER a, ULONG addr, USHORT *out)
{
    ULONG i;
    e1000_wr32(a, E1000_REG_EERD, E1000_EERD_START | ((addr & 0xFFu) << 8));
    for (i = 0u; i < 2000u; ++i) {
        ULONG v = e1000_rd32(a, E1000_REG_EERD);
        if ((v & E1000_EERD_DONE) != 0u) {
            *out = (USHORT)(v >> 16);
            return TRUE;
        }
        KeStallExecutionProcessor(5u);
    }
    return FALSE;
}

static VOID
e1000_read_mac(PGXPNET_ADAPTER a, UCHAR mac[6])
{
    ULONG ral = e1000_rd32(a, E1000_REG_RAL0);
    ULONG rah = e1000_rd32(a, E1000_REG_RAH0);
    USHORT w0, w1, w2;

    mac[0] = (UCHAR)(ral & 0xFFu);
    mac[1] = (UCHAR)((ral >> 8) & 0xFFu);
    mac[2] = (UCHAR)((ral >> 16) & 0xFFu);
    mac[3] = (UCHAR)((ral >> 24) & 0xFFu);
    mac[4] = (UCHAR)(rah & 0xFFu);
    mac[5] = (UCHAR)((rah >> 8) & 0xFFu);
    if (gxp_mac_valid(mac)) {
        return;
    }

    if (e1000_read_eeprom_word(a, 0u, &w0) &&
        e1000_read_eeprom_word(a, 1u, &w1) &&
        e1000_read_eeprom_word(a, 2u, &w2)) {
        mac[0] = (UCHAR)(w0 & 0xFFu);
        mac[1] = (UCHAR)(w0 >> 8);
        mac[2] = (UCHAR)(w1 & 0xFFu);
        mac[3] = (UCHAR)(w1 >> 8);
        mac[4] = (UCHAR)(w2 & 0xFFu);
        mac[5] = (UCHAR)(w2 >> 8);
    }
}

static VOID
e1000_hw_stop(PGXPNET_ADAPTER a)
{
    if (!a->MmioMapped) {
        return;
    }
    e1000_wr32(a, E1000_REG_IMC, 0xFFFFFFFFu);
    e1000_wr32(a, E1000_REG_RCTL, 0u);
    e1000_wr32(a, E1000_REG_TCTL, 0u);
    (void)e1000_rd32(a, E1000_REG_ICR);
}

static BOOLEAN
e1000_hw_link(PGXPNET_ADAPTER a)
{
    return (e1000_rd32(a, E1000_REG_STATUS) & E1000_STATUS_LU) != 0u;
}

static VOID
e1000_apply_filter(PGXPNET_ADAPTER a)
{
    ULONG mta[128];
    ULONG rctl = E1000_RCTL_EN | E1000_RCTL_SECRC;
    ULONG i;

    gxp_zero(mta, (ULONG)sizeof(mta));
    if ((a->PacketFilter & NDIS_PACKET_TYPE_PROMISCUOUS) != 0u) {
        rctl |= E1000_RCTL_UPE | E1000_RCTL_MPE | E1000_RCTL_BAM;
    } else {
        if ((a->PacketFilter & NDIS_PACKET_TYPE_BROADCAST) != 0u) {
            rctl |= E1000_RCTL_BAM;
        }
        if ((a->PacketFilter & NDIS_PACKET_TYPE_ALL_MULTICAST) != 0u) {
            rctl |= E1000_RCTL_MPE;
        } else if ((a->PacketFilter & NDIS_PACKET_TYPE_MULTICAST) != 0u) {
            for (i = 0u; i < a->McastCount && i < GXPNET_MAX_MCAST; ++i) {
                ULONG hash = (((ULONG)a->McastList[i][4] >> 4) & 0x0Fu) |
                             ((ULONG)a->McastList[i][5] << 4);
                mta[(hash >> 5) & 0x7Fu] |= (1u << (hash & 0x1Fu));
            }
        }
    }
    for (i = 0u; i < 128u; ++i) {
        e1000_wr32(a, E1000_REG_MTA_BASE + i * 4u, mta[i]);
    }
    e1000_wr32(a, E1000_REG_RCTL, rctl);
}

static BOOLEAN
e1000_hw_start(PGXPNET_ADAPTER a)
{
    E1000_RX_DESC *rx;
    E1000_TX_DESC *tx;
    ULONGLONG dmaBase = (ULONGLONG)a->DmaPhys.QuadPart;
    ULONGLONG rxPhys  = dmaBase + GXPNET_OFF_RXRING;
    ULONGLONG txPhys  = dmaBase + GXPNET_OFF_TXRING;
    ULONG ral, rah, i;

    e1000_wr32(a, E1000_REG_IMC, 0xFFFFFFFFu);
    (void)e1000_rd32(a, E1000_REG_ICR);
    e1000_wr32(a, E1000_REG_CTRL, e1000_rd32(a, E1000_REG_CTRL) | E1000_CTRL_RST);
    KeStallExecutionProcessor(50u);
    e1000_wr32(a, E1000_REG_IMC, 0xFFFFFFFFu);
    (void)e1000_rd32(a, E1000_REG_ICR);
    e1000_wr32(a, E1000_REG_CTRL,
               E1000_CTRL_FD | E1000_CTRL_ASDE | E1000_CTRL_SLU | E1000_CTRL_SPEED_1K);

    ral = (ULONG)a->CurrMac[0] | ((ULONG)a->CurrMac[1] << 8) |
          ((ULONG)a->CurrMac[2] << 16) | ((ULONG)a->CurrMac[3] << 24);
    rah = (ULONG)a->CurrMac[4] | ((ULONG)a->CurrMac[5] << 8) | (1u << 31);
    e1000_wr32(a, E1000_REG_RAL0, ral);
    e1000_wr32(a, E1000_REG_RAH0, rah);

    rx = (E1000_RX_DESC *)(a->DmaVirt + GXPNET_OFF_RXRING);
    tx = (E1000_TX_DESC *)(a->DmaVirt + GXPNET_OFF_TXRING);
    gxp_zero(rx, GXPNET_RING_LEN * (ULONG)sizeof(E1000_RX_DESC));
    gxp_zero(tx, GXPNET_RING_LEN * (ULONG)sizeof(E1000_TX_DESC));
    for (i = 0u; i < GXPNET_RING_LEN; ++i) {
        rx[i].BufferAddr = dmaBase + GXPNET_OFF_RXBUFS + (ULONGLONG)i * GXPNET_BUF_STRIDE;
    }

    a->RxCons = 0u;
    a->TxProd = 0u;
    a->TxCons = 0u;
    a->TxInFlight = 0u;
    gxp_barrier();

    e1000_wr32(a, E1000_REG_RDBAL, (ULONG)(rxPhys & 0xFFFFFFFFULL));
    e1000_wr32(a, E1000_REG_RDBAH, (ULONG)(rxPhys >> 32));
    e1000_wr32(a, E1000_REG_RDLEN, GXPNET_RING_LEN * (ULONG)sizeof(E1000_RX_DESC));
    e1000_wr32(a, E1000_REG_RDH, 0u);
    e1000_wr32(a, E1000_REG_RDT, GXPNET_RING_LEN - 1u);

    e1000_wr32(a, E1000_REG_TDBAL, (ULONG)(txPhys & 0xFFFFFFFFULL));
    e1000_wr32(a, E1000_REG_TDBAH, (ULONG)(txPhys >> 32));
    e1000_wr32(a, E1000_REG_TDLEN, GXPNET_RING_LEN * (ULONG)sizeof(E1000_TX_DESC));
    e1000_wr32(a, E1000_REG_TDH, 0u);
    e1000_wr32(a, E1000_REG_TDT, 0u);
    e1000_wr32(a, E1000_REG_TIPG, 0x0060200Au);
    e1000_wr32(a, E1000_REG_TCTL,
               E1000_TCTL_EN | E1000_TCTL_PSP |
               (0x10u << E1000_TCTL_CT_SHIFT) | (0x40u << E1000_TCTL_COLD_SHIFT));

    e1000_apply_filter(a);
    e1000_wr32(a, E1000_REG_IMS, E1000_IMS_MASK);
    return TRUE;
}

/* ------------------------------------------------------------------------- */
/* Shared TX / RX ring processing & link indication                          */
/* ------------------------------------------------------------------------- */

static VOID
gxp_hw_stop(PGXPNET_ADAPTER a)
{
    if (a->NicKind == GXPNET_NIC_PCNET) {
        pcnet_hw_stop(a);
    } else {
        e1000_hw_stop(a);
    }
}

static BOOLEAN
gxp_hw_link(PGXPNET_ADAPTER a)
{
    return (a->NicKind == GXPNET_NIC_PCNET) ? pcnet_hw_link(a) : e1000_hw_link(a);
}

static VOID
gxp_hw_apply_filter(PGXPNET_ADAPTER a)
{
    if (a->NicKind == GXPNET_NIC_PCNET) {
        pcnet_apply_filter(a);
    } else {
        e1000_apply_filter(a);
    }
}

static VOID
gxp_update_link_locked(PGXPNET_ADAPTER a, BOOLEAN *changed, BOOLEAN *newUp)
{
    BOOLEAN up = gxp_hw_link(a);
    *changed = (!a->MediaIndicated || up != a->LinkUp) ? TRUE : FALSE;
    a->LinkUp = up;
    a->MediaIndicated = TRUE;
    *newUp = up;
}

static VOID
gxp_indicate_frame(PGXPNET_ADAPTER a, const UCHAR *frame, ULONG len)
{
    PNDIS_PACKET pkt = a->RxPkt;
    PNDIS_BUFFER buf = a->RxBuf;
    PNDIS_PACKET_OOB_DATA oob;
    NDIS_STATUS st;

    if (len < GXPNET_ETH_HDR_LEN || len > GXPNET_ETH_MAX_FRAME || !pkt) {
        return;
    }

    gxp_copy(a->RxScratch, frame, len);
    gxp_ndis_reinit_packet(pkt);

    if (buf != NULL) {
        NdisFreeBuffer(buf);
        a->RxBuf = NULL;
    }
    NdisAllocateBuffer(&st, &buf, a->RxBufPool, a->RxScratch, len);
    if (st != NDIS_STATUS_SUCCESS || buf == NULL) {
        a->RxNoBuf++;
        return;
    }
    a->RxBuf = buf;

    gxp_ndis_chain_buffer_at_front(pkt, buf);
    oob = gxp_ndis_oob(pkt);
    oob->HeaderSize = GXPNET_ETH_HDR_LEN;
    /* NDIS_STATUS_RESOURCES forces synchronous copy so RxScratch can be reused immediately */
    oob->Status = NDIS_STATUS_RESOURCES;

    gxp_ndis_indicate_receive_packet(a->AdapterHandle, &pkt, 1u);
}

static VOID
gxp_complete_tx_locked(PGXPNET_ADAPTER a, PNDIS_PACKET *doneList, ULONG *doneCount)
{
    ULONG n = 0u;
    while (a->TxInFlight > 0u && n < GXPNET_RING_LEN) {
        ULONG idx = a->TxCons;
        BOOLEAN done = FALSE;
        BOOLEAN err = FALSE;

        if (a->NicKind == GXPNET_NIC_PCNET) {
            PCNET_DESC32 *tx = (PCNET_DESC32 *)(a->DmaVirt + GXPNET_OFF_TXRING);
            ULONG st = tx[idx].Status;
            if ((st & 0x80000000u) != 0u) {
                break;
            }
            done = TRUE;
            if ((st & 0x40000000u) != 0u) {
                err = TRUE;
            }
        } else {
            E1000_TX_DESC *tx = (E1000_TX_DESC *)(a->DmaVirt + GXPNET_OFF_TXRING);
            if ((tx[idx].Status & 0x01u) == 0u) {
                break;
            }
            done = TRUE;
        }

        if (!done) {
            break;
        }
        if (err) {
            a->TxErr++;
        } else {
            a->TxOk++;
        }
        if (a->TxPackets[idx] != NULL) {
            doneList[n++] = a->TxPackets[idx];
            a->TxPackets[idx] = NULL;
        }
        a->TxCons = (idx + 1u) & GXPNET_RING_MASK;
        a->TxInFlight--;
    }
    *doneCount = n;
}

static ULONG
gxp_copy_packet_to_buf(PNDIS_PACKET pkt, UCHAR *dst, ULONG cap)
{
    PNDIS_BUFFER buf = pkt->Private.Head;
    ULONG total = 0u;
    while (buf != NULL) {
        PVOID va = NULL;
        UINT len = 0u;
        NdisQueryBufferSafe(buf, &va, &len, NormalPagePriority);
        if (len > 0u) {
            if (va == NULL || total + len > cap) {
                return 0u;
            }
            gxp_copy(dst + total, va, len);
            total += len;
        }
        buf = buf->Next;
    }
    return total;
}

/* ------------------------------------------------------------------------- */
/* NDIS 5.1 / 5.0 Miniport Handlers                                          */
/* ------------------------------------------------------------------------- */

static VOID NTAPI
GxpNetShutdown(IN PVOID ShutdownContext)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)ShutdownContext;
    if (a != NULL) {
        a->Halting = TRUE;
        gxp_hw_stop(a);
    }
}

static VOID NTAPI
GxpNetIsr(
    OUT PBOOLEAN InterruptRecognized,
    OUT PBOOLEAN QueueMiniportHandleInterrupt,
    IN NDIS_HANDLE MiniportAdapterContext)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    *InterruptRecognized = FALSE;
    *QueueMiniportHandleInterrupt = FALSE;

    if (!a || a->Halting) {
        return;
    }

    if (a->NicKind == GXPNET_NIC_PCNET) {
        ULONG csr0 = pcnet_rd_csr(a, 0u);
        if ((csr0 & PCNET_CSR0_INTR) == 0u) {
            return;
        }
        /* Clear INEA and W1C interrupt status bits so shared IRQ 11 deasserts */
        pcnet_wr_csr(a, 0u, csr0 & PCNET_CSR0_W1C);
        *InterruptRecognized = TRUE;
        *QueueMiniportHandleInterrupt = TRUE;
    } else {
        ULONG icr = e1000_rd32(a, E1000_REG_ICR);
        if (icr == 0u) {
            return;
        }
        e1000_wr32(a, E1000_REG_IMC, 0xFFFFFFFFu);
        *InterruptRecognized = TRUE;
        *QueueMiniportHandleInterrupt = TRUE;
    }
}

static VOID NTAPI
GxpNetHandleInterrupt(IN NDIS_HANDLE MiniportAdapterContext)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    PNDIS_PACKET txDone[GXPNET_RING_LEN];
    ULONG txDoneCount = 0u;
    ULONG budget;
    BOOLEAN linkChanged = FALSE;
    BOOLEAN linkUp = FALSE;
    ULONG i;

    if (!a || a->Halting) {
        return;
    }

    /* 1. Drain completed TX descriptors under lock, then complete outside lock */
    NdisDprAcquireSpinLock(&a->Lock);
    gxp_complete_tx_locked(a, txDone, &txDoneCount);
    gxp_update_link_locked(a, &linkChanged, &linkUp);
    NdisDprReleaseSpinLock(&a->Lock);

    for (i = 0u; i < txDoneCount; ++i) {
        NdisMSendComplete(a->AdapterHandle, txDone[i], NDIS_STATUS_SUCCESS);
    }

    if (linkChanged) {
        NdisMIndicateStatus(a->AdapterHandle,
                            linkUp ? NDIS_STATUS_MEDIA_CONNECT : NDIS_STATUS_MEDIA_DISCONNECT,
                            NULL, 0u);
        NdisMIndicateStatusComplete(a->AdapterHandle);
    }

    /* 2. Drain bounded RX burst (up to 32 frames per DPC) */
    for (budget = 0u; budget < GXPNET_RING_LEN && !a->Halting; ++budget) {
        ULONG frameLen = 0u;
        const UCHAR *srcBuf = NULL;
        ULONG idx = a->RxCons;

        if (a->NicKind == GXPNET_NIC_PCNET) {
            PCNET_DESC32 *rx = (PCNET_DESC32 *)(a->DmaVirt + GXPNET_OFF_RXRING);
            ULONG st = rx[idx].Status;
            if ((st & 0x80000000u) != 0u) {
                break;
            }
            if ((st & 0x40000000u) == 0u && (st & 0x03000000u) == 0x03000000u) {
                ULONG mcnt = rx[idx].Misc & 0x0FFFu;
                /* Strip 4-byte IEEE 802.3 FCS appended by AuroraCsm / QEMU PCnet */
                if (mcnt >= (GXPNET_ETH_HDR_LEN + 4u)) {
                    mcnt -= 4u;
                }
                if (mcnt >= GXPNET_ETH_HDR_LEN && mcnt <= GXPNET_ETH_MAX_FRAME) {
                    frameLen = mcnt;
                    srcBuf = a->DmaVirt + GXPNET_OFF_RXBUFS + idx * GXPNET_BUF_STRIDE;
                    a->RxOk++;
                } else {
                    a->RxErr++;
                }
            } else {
                a->RxErr++;
            }

            if (frameLen > 0u && srcBuf != NULL) {
                gxp_indicate_frame(a, srcBuf, frameLen);
            }

            /* Re-arm RX descriptor for hardware */
            rx[idx].Misc = 0u;
            gxp_barrier();
            rx[idx].Status = 0x8000F000u | ((ULONG)(-(LONG)GXPNET_PCNET_RX_CAP) & 0x0FFFu);
            a->RxCons = (idx + 1u) & GXPNET_RING_MASK;
        } else {
            E1000_RX_DESC *rx = (E1000_RX_DESC *)(a->DmaVirt + GXPNET_OFF_RXRING);
            UCHAR st = rx[idx].Status;
            if ((st & 0x01u) == 0u) {
                break;
            }
            if ((st & 0x02u) != 0u && rx[idx].Errors == 0u &&
                rx[idx].Length >= GXPNET_ETH_HDR_LEN &&
                rx[idx].Length <= GXPNET_ETH_MAX_FRAME) {
                frameLen = rx[idx].Length;
                srcBuf = a->DmaVirt + GXPNET_OFF_RXBUFS + idx * GXPNET_BUF_STRIDE;
                a->RxOk++;
            } else {
                a->RxErr++;
            }

            if (frameLen > 0u && srcBuf != NULL) {
                gxp_indicate_frame(a, srcBuf, frameLen);
            }

            rx[idx].Status = 0u;
            rx[idx].Errors = 0u;
            gxp_barrier();
            e1000_wr32(a, E1000_REG_RDT, idx);
            a->RxCons = (idx + 1u) & GXPNET_RING_MASK;
        }
    }

    /* 3. Re-enable adapter interrupts */
    if (!a->Halting) {
        if (a->NicKind == GXPNET_NIC_PCNET) {
            pcnet_wr_csr(a, 0u, PCNET_CSR0_INEA);
        } else {
            e1000_wr32(a, E1000_REG_IMS, E1000_IMS_MASK);
        }
    }
}

static VOID NTAPI
GxpNetSendPackets(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PPNDIS_PACKET PacketArray,
    IN UINT NumberOfPackets)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    PNDIS_PACKET txDone[GXPNET_RING_LEN];
    ULONG txDoneCount = 0u;
    UINT i;

    for (i = 0u; i < NumberOfPackets; ++i) {
        PNDIS_PACKET pkt = PacketArray[i];
        NDIS_STATUS status = NDIS_STATUS_PENDING;
        ULONG idx;
        ULONG len;
        UCHAR *dst;

        NdisAcquireSpinLock(&a->Lock);
        gxp_complete_tx_locked(a, txDone, &txDoneCount);

        if (a->Halting) {
            status = NDIS_STATUS_FAILURE;
        } else if (a->TxInFlight >= GXPNET_RING_LEN - 1u) {
            status = NDIS_STATUS_RESOURCES;
        } else {
            idx = a->TxProd;
            dst = a->DmaVirt + GXPNET_OFF_TXBUFS + idx * GXPNET_BUF_STRIDE;
            len = gxp_copy_packet_to_buf(pkt, dst, GXPNET_ETH_MAX_FRAME);
            if (len < GXPNET_ETH_HDR_LEN || len > GXPNET_ETH_MAX_FRAME) {
                a->TxErr++;
                status = NDIS_STATUS_INVALID_PACKET;
            } else {
                if (len < GXPNET_ETH_MIN_FRAME) {
                    gxp_zero(dst + len, GXPNET_ETH_MIN_FRAME - len);
                    len = GXPNET_ETH_MIN_FRAME;
                }
                a->TxPackets[idx] = pkt;
                if (a->NicKind == GXPNET_NIC_PCNET) {
                    PCNET_DESC32 *tx = (PCNET_DESC32 *)(a->DmaVirt + GXPNET_OFF_TXRING);
                    tx[idx].Addr = a->DmaPhys.LowPart + GXPNET_OFF_TXBUFS + idx * GXPNET_BUF_STRIDE;
                    tx[idx].Misc = 0u;
                    tx[idx].Reserved = 0u;
                    gxp_barrier();
                    tx[idx].Status = 0x8300F000u | ((ULONG)(-(LONG)len) & 0x0FFFu);
                    a->TxProd = (idx + 1u) & GXPNET_RING_MASK;
                    a->TxInFlight++;
                    pcnet_wr_csr(a, 0u, PCNET_CSR0_INEA | PCNET_CSR0_TDMD);
                } else {
                    E1000_TX_DESC *tx = (E1000_TX_DESC *)(a->DmaVirt + GXPNET_OFF_TXRING);
                    tx[idx].BufferAddr = (ULONGLONG)a->DmaPhys.QuadPart +
                                         GXPNET_OFF_TXBUFS + (ULONGLONG)idx * GXPNET_BUF_STRIDE;
                    tx[idx].Length = (USHORT)len;
                    tx[idx].Cso = 0u;
                    tx[idx].Cmd = 0x0Bu; /* EOP | IFCS | RS */
                    tx[idx].Status = 0u;
                    tx[idx].Css = 0u;
                    tx[idx].Special = 0u;
                    gxp_barrier();
                    a->TxProd = (idx + 1u) & GXPNET_RING_MASK;
                    a->TxInFlight++;
                    e1000_wr32(a, E1000_REG_TDT, a->TxProd);
                }
            }
        }
        NdisReleaseSpinLock(&a->Lock);

        while (txDoneCount > 0u) {
            NdisMSendComplete(a->AdapterHandle, txDone[--txDoneCount], NDIS_STATUS_SUCCESS);
        }
        if (status != NDIS_STATUS_PENDING) {
            NdisMSendComplete(a->AdapterHandle, pkt, status);
        }
    }
}

static VOID NTAPI
GxpNetReturnPacket(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PNDIS_PACKET Packet)
{
    (void)MiniportAdapterContext;
    (void)Packet;
}

static VOID NTAPI
GxpNetCancelSendPackets(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN PVOID CancelId)
{
    (void)MiniportAdapterContext;
    (void)CancelId;
}

static VOID NTAPI
GxpNetPnPEventNotify(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_DEVICE_PNP_EVENT PnPEvent,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    (void)InformationBuffer;
    (void)InformationBufferLength;
    if (a != NULL && PnPEvent == NdisDevicePnPEventSurpriseRemoved) {
        a->Halting = TRUE;
        gxp_hw_stop(a);
    }
}

static BOOLEAN NTAPI
GxpNetCheckForHang(IN NDIS_HANDLE MiniportAdapterContext)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    BOOLEAN changed = FALSE;
    BOOLEAN linkUp = FALSE;

    if (!a || a->Halting) {
        return FALSE;
    }

    NdisAcquireSpinLock(&a->Lock);
    gxp_update_link_locked(a, &changed, &linkUp);
    NdisReleaseSpinLock(&a->Lock);

    if (changed) {
        NdisMIndicateStatus(a->AdapterHandle,
                            linkUp ? NDIS_STATUS_MEDIA_CONNECT : NDIS_STATUS_MEDIA_DISCONNECT,
                            NULL, 0u);
        NdisMIndicateStatusComplete(a->AdapterHandle);
    }
    return FALSE;
}

static NDIS_STATUS NTAPI
GxpNetReset(
    OUT PBOOLEAN AddressingReset,
    IN NDIS_HANDLE MiniportAdapterContext)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    PNDIS_PACKET pending[GXPNET_RING_LEN];
    ULONG count = 0u;
    BOOLEAN ok;
    ULONG i;

    *AddressingReset = FALSE;
    if (!a || a->Halting) {
        return NDIS_STATUS_FAILURE;
    }

    NdisAcquireSpinLock(&a->Lock);
    gxp_hw_stop(a);
    for (i = 0u; i < GXPNET_RING_LEN; ++i) {
        if (a->TxPackets[i] != NULL) {
            pending[count++] = a->TxPackets[i];
            a->TxPackets[i] = NULL;
        }
    }
    ok = (a->NicKind == GXPNET_NIC_PCNET) ? pcnet_hw_start(a) : e1000_hw_start(a);
    NdisReleaseSpinLock(&a->Lock);

    for (i = 0u; i < count; ++i) {
        NdisMSendComplete(a->AdapterHandle, pending[i], NDIS_STATUS_FAILURE);
    }
    return ok ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
}

static NDIS_STATUS NTAPI
GxpNetQueryInformation(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_OID Oid,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength,
    OUT PULONG BytesWritten,
    OUT PULONG BytesNeeded)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    static const char pcnetDesc[] = "AuroraCsm AMD PCnet-PCI Ethernet Adapter (GlassXP)";
    static const char e1000Desc[] = "AuroraCsm Intel 82540EM Gigabit Ethernet Adapter (GlassXP)";
    ULONG u32 = 0u;
    USHORT u16 = 0u;
    const VOID *src = &u32;
    ULONG len = (ULONG)sizeof(u32);

    *BytesWritten = 0u;
    *BytesNeeded = 0u;

    switch (Oid) {
    case OID_GEN_SUPPORTED_LIST:
        src = g_GxpNetSupportedOids;
        len = (ULONG)sizeof(g_GxpNetSupportedOids);
        break;
    case OID_GEN_HARDWARE_STATUS:
        u32 = (ULONG)NdisHardwareStatusReady;
        break;
    case OID_GEN_MEDIA_SUPPORTED:
    case OID_GEN_MEDIA_IN_USE:
        u32 = (ULONG)NdisMedium802_3;
        break;
    case OID_GEN_MAXIMUM_LOOKAHEAD:
    case OID_GEN_MAXIMUM_FRAME_SIZE:
        u32 = GXPNET_ETH_MTU;
        break;
    case OID_GEN_LINK_SPEED:
        /* Units of 100 bps: 100 Mbps for PCnet, 1 Gbps for e1000 */
        u32 = (a->NicKind == GXPNET_NIC_E1000) ? 10000000u : 1000000u;
        break;
    case OID_GEN_TRANSMIT_BUFFER_SPACE:
    case OID_GEN_RECEIVE_BUFFER_SPACE:
        u32 = GXPNET_RING_LEN * GXPNET_ETH_MAX_FRAME;
        break;
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:
    case OID_GEN_MAXIMUM_TOTAL_SIZE:
        u32 = GXPNET_ETH_MAX_FRAME;
        break;
    case OID_GEN_VENDOR_ID:
        u32 = ((ULONG)a->PermMac[0] << 16) | ((ULONG)a->PermMac[1] << 8) | (ULONG)a->PermMac[2];
        break;
    case OID_GEN_VENDOR_DESCRIPTION:
        if (a->NicKind == GXPNET_NIC_PCNET) {
            src = pcnetDesc;
            len = (ULONG)sizeof(pcnetDesc);
        } else {
            src = e1000Desc;
            len = (ULONG)sizeof(e1000Desc);
        }
        break;
    case OID_GEN_VENDOR_DRIVER_VERSION:
        u32 = 0x00010000u;
        break;
    case OID_GEN_CURRENT_PACKET_FILTER:
        u32 = a->PacketFilter;
        break;
    case OID_GEN_CURRENT_LOOKAHEAD:
        u32 = a->Lookahead;
        break;
    case OID_GEN_DRIVER_VERSION:
        u16 = g_GxpNetNdis51 ? 0x0501u : 0x0500u;
        src = &u16;
        len = (ULONG)sizeof(u16);
        break;
    case OID_GEN_MAC_OPTIONS:
        u32 = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA |
              NDIS_MAC_OPTION_TRANSFERS_NOT_PEND |
              NDIS_MAC_OPTION_RECEIVE_SERIALIZED |
              NDIS_MAC_OPTION_NO_LOOPBACK;
        break;
    case OID_GEN_MEDIA_CONNECT_STATUS:
        a->LinkUp = gxp_hw_link(a);
        u32 = a->LinkUp ? (ULONG)NdisMediaStateConnected : (ULONG)NdisMediaStateDisconnected;
        break;
    case OID_GEN_MAXIMUM_SEND_PACKETS:
        u32 = 16u;
        break;
    case OID_GEN_XMIT_OK:
        u32 = a->TxOk;
        break;
    case OID_GEN_RCV_OK:
        u32 = a->RxOk;
        break;
    case OID_GEN_XMIT_ERROR:
        u32 = a->TxErr;
        break;
    case OID_GEN_RCV_ERROR:
        u32 = a->RxErr;
        break;
    case OID_GEN_RCV_NO_BUFFER:
        u32 = a->RxNoBuf;
        break;
    case OID_802_3_PERMANENT_ADDRESS:
        src = a->PermMac;
        len = 6u;
        break;
    case OID_802_3_CURRENT_ADDRESS:
        src = a->CurrMac;
        len = 6u;
        break;
    case OID_802_3_MULTICAST_LIST:
        src = a->McastList;
        len = a->McastCount * 6u;
        break;
    case OID_802_3_MAXIMUM_LIST_SIZE:
        u32 = GXPNET_MAX_MCAST;
        break;
    case OID_802_3_RCV_ERROR_ALIGNMENT:
    case OID_802_3_XMIT_ONE_COLLISION:
    case OID_802_3_XMIT_MORE_COLLISIONS:
        u32 = 0u;
        break;
    default:
        return NDIS_STATUS_INVALID_OID;
    }

    if (InformationBufferLength < len) {
        *BytesNeeded = len;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    if (len > 0u) {
        if (!InformationBuffer) {
            return NDIS_STATUS_INVALID_DATA;
        }
        gxp_copy(InformationBuffer, src, len);
    }
    *BytesWritten = len;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI
GxpNetSetInformation(
    IN NDIS_HANDLE MiniportAdapterContext,
    IN NDIS_OID Oid,
    IN PVOID InformationBuffer,
    IN ULONG InformationBufferLength,
    OUT PULONG BytesRead,
    OUT PULONG BytesNeeded)
{
    PGXPNET_ADAPTER a = (PGXPNET_ADAPTER)MiniportAdapterContext;
    *BytesRead = 0u;
    *BytesNeeded = 0u;

    switch (Oid) {
    case OID_GEN_CURRENT_PACKET_FILTER: {
        ULONG filter;
        if (InformationBufferLength < sizeof(ULONG)) {
            *BytesNeeded = (ULONG)sizeof(ULONG);
            return NDIS_STATUS_INVALID_LENGTH;
        }
        if (!InformationBuffer) {
            return NDIS_STATUS_INVALID_DATA;
        }
        gxp_copy(&filter, InformationBuffer, (ULONG)sizeof(ULONG));
        if ((filter & ~(ULONG)(NDIS_PACKET_TYPE_DIRECTED |
                               NDIS_PACKET_TYPE_MULTICAST |
                               NDIS_PACKET_TYPE_ALL_MULTICAST |
                               NDIS_PACKET_TYPE_BROADCAST |
                               NDIS_PACKET_TYPE_PROMISCUOUS)) != 0u) {
            return NDIS_STATUS_NOT_SUPPORTED;
        }
        NdisAcquireSpinLock(&a->Lock);
        a->PacketFilter = filter;
        gxp_hw_apply_filter(a);
        NdisReleaseSpinLock(&a->Lock);
        *BytesRead = (ULONG)sizeof(ULONG);
        return NDIS_STATUS_SUCCESS;
    }
    case OID_GEN_CURRENT_LOOKAHEAD: {
        ULONG look;
        if (InformationBufferLength < sizeof(ULONG)) {
            *BytesNeeded = (ULONG)sizeof(ULONG);
            return NDIS_STATUS_INVALID_LENGTH;
        }
        if (!InformationBuffer) {
            return NDIS_STATUS_INVALID_DATA;
        }
        gxp_copy(&look, InformationBuffer, (ULONG)sizeof(ULONG));
        if (look > GXPNET_ETH_MTU) {
            return NDIS_STATUS_INVALID_DATA;
        }
        a->Lookahead = look;
        *BytesRead = (ULONG)sizeof(ULONG);
        return NDIS_STATUS_SUCCESS;
    }
    case OID_802_3_MULTICAST_LIST: {
        ULONG count;
        if ((InformationBufferLength % 6u) != 0u) {
            return NDIS_STATUS_INVALID_LENGTH;
        }
        count = InformationBufferLength / 6u;
        if (count > GXPNET_MAX_MCAST) {
            return NDIS_STATUS_MULTICAST_FULL;
        }
        if (InformationBufferLength > 0u && !InformationBuffer) {
            return NDIS_STATUS_INVALID_DATA;
        }
        NdisAcquireSpinLock(&a->Lock);
        a->McastCount = count;
        if (InformationBufferLength > 0u) {
            gxp_copy(a->McastList, InformationBuffer, InformationBufferLength);
        }
        gxp_hw_apply_filter(a);
        NdisReleaseSpinLock(&a->Lock);
        *BytesRead = InformationBufferLength;
        return NDIS_STATUS_SUCCESS;
    }
    default:
        return NDIS_STATUS_INVALID_OID;
    }
}

static VOID
gxp_free_adapter(PGXPNET_ADAPTER a)
{
    if (!a) {
        return;
    }
    a->Halting = TRUE;
    gxp_hw_stop(a);

    if (a->ShutdownRegistered) {
        NdisMDeregisterAdapterShutdownHandler(a->AdapterHandle);
        a->ShutdownRegistered = FALSE;
    }
    if (a->IrqRegistered) {
        NdisMDeregisterInterrupt(&a->Interrupt);
        a->IrqRegistered = FALSE;
    }
    if (a->RxBuf != NULL) {
        NdisFreeBuffer(a->RxBuf);
        a->RxBuf = NULL;
    }
    if (a->RxPkt != NULL) {
        NdisFreePacket(a->RxPkt);
        a->RxPkt = NULL;
    }
    if (a->RxBufPool != NULL) {
        NdisFreeBufferPool(a->RxBufPool);
        a->RxBufPool = NULL;
    }
    if (a->RxPktPool != NULL) {
        NdisFreePacketPool(a->RxPktPool);
        a->RxPktPool = NULL;
    }
    if (a->DmaVirt != NULL) {
        NdisMFreeSharedMemory(a->AdapterHandle, GXPNET_DMA_TOTAL, FALSE, a->DmaVirt, a->DmaPhys);
        a->DmaVirt = NULL;
    }
    if (a->MapRegsAllocated) {
        NdisMFreeMapRegisters(a->AdapterHandle);
        a->MapRegsAllocated = FALSE;
    }
    if (a->IoRegistered) {
        NdisMDeregisterIoPortRange(a->AdapterHandle, a->IoPortStart, a->IoPortLen, a->IoPortBase);
        a->IoRegistered = FALSE;
    }
    if (a->MmioMapped) {
        NdisMUnmapIoSpace(a->AdapterHandle, a->MmioBase, a->MmioLen);
        a->MmioMapped = FALSE;
    }
    NdisFreeSpinLock(&a->Lock);
    NdisFreeMemory(a, (UINT)sizeof(*a), 0u);
}

static VOID NTAPI
GxpNetHalt(IN NDIS_HANDLE MiniportAdapterContext)
{
    gxp_free_adapter((PGXPNET_ADAPTER)MiniportAdapterContext);
}

static NDIS_STATUS NTAPI
GxpNetInitialize(
    OUT PNDIS_STATUS OpenErrorStatus,
    OUT PUINT SelectedMediumIndex,
    IN PNDIS_MEDIUM MediumArray,
    IN UINT MediumArraySize,
    IN NDIS_HANDLE MiniportAdapterHandle,
    IN NDIS_HANDLE WrapperConfigurationContext)
{
    PGXPNET_ADAPTER a = NULL;
    GXPNET_PCI_HDR pci;
    NDIS_STATUS st;
    ULONG nicKind = 0u;
    UINT i;
    ULONG attrFlags;
    UINT resBufLen = 512u;
    PNDIS_RESOURCE_LIST resList = NULL;
    BOOLEAN foundPort = FALSE;
    BOOLEAN foundMem = FALSE;
    BOOLEAN foundIrq = FALSE;
    UINT portStart = 0u, portLen = 0u;
    NDIS_PHYSICAL_ADDRESS memStart;
    UINT memLen = 0u;
    UINT irqVec = 0u, irqLvl = 0u;
    NDIS_HANDLE cfgHandle = NULL;

    *OpenErrorStatus = NDIS_STATUS_SUCCESS;
    memStart.QuadPart = 0;

    /* 1. Locate 802.3 Ethernet in caller's medium array */
    for (i = 0u; i < MediumArraySize; ++i) {
        if (MediumArray[i] == NdisMedium802_3) {
            *SelectedMediumIndex = i;
            break;
        }
    }
    if (i >= MediumArraySize) {
        return NDIS_STATUS_UNSUPPORTED_MEDIA;
    }

    /* 2. Verify exact PCI VEN/DEV and Ethernet class before touching resources */
    gxp_zero(&pci, (ULONG)sizeof(pci));
    if (NdisReadPciSlotInformation(MiniportAdapterHandle, 0u, 0u, &pci, (ULONG)sizeof(pci)) < sizeof(pci)) {
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }
    if (pci.BaseClass != 0x02u || pci.SubClass != 0x00u || (pci.HeaderType & 0x7Fu) != 0x00u) {
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }
    if (pci.VendorID == GXPNET_PCI_VEN_AMD && pci.DeviceID == GXPNET_PCI_DEV_PCNET) {
        nicKind = GXPNET_NIC_PCNET;
    } else if (pci.VendorID == GXPNET_PCI_VEN_INTEL && pci.DeviceID == GXPNET_PCI_DEV_E1000) {
        nicKind = GXPNET_NIC_E1000;
    } else {
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }

    /* 3. Allocate adapter context */
    st = NdisAllocateMemoryWithTag((PVOID *)&a, (UINT)sizeof(*a), GXPNET_TAG);
    if (st != NDIS_STATUS_SUCCESS || a == NULL) {
        return NDIS_STATUS_RESOURCES;
    }
    gxp_zero(a, (ULONG)sizeof(*a));
    a->AdapterHandle = MiniportAdapterHandle;
    a->NicKind = nicKind;
    a->VendorID = pci.VendorID;
    a->DeviceID = pci.DeviceID;
    a->Lookahead = GXPNET_ETH_MTU;
    a->PacketFilter = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_BROADCAST;
    NdisAllocateSpinLock(&a->Lock);

    /* 4. Declare deserialized PCI bus-master attributes */
    attrFlags = NDIS_ATTRIBUTE_DESERIALIZE | NDIS_ATTRIBUTE_BUS_MASTER;
    if (g_GxpNetNdis51) {
        attrFlags |= NDIS_ATTRIBUTE_USES_SAFE_BUFFER_APIS;
    }
    NdisMSetAttributesEx(MiniportAdapterHandle, a, 2u, attrFlags, NdisInterfacePci);

    /* 5. Query PnP-assigned PCI resources (BAR0 I/O or MMIO + IRQ) */
    st = NdisAllocateMemoryWithTag((PVOID *)&resList, resBufLen, GXPNET_TAG);
    if (st != NDIS_STATUS_SUCCESS || resList == NULL) {
        gxp_free_adapter(a);
        return NDIS_STATUS_RESOURCES;
    }
    gxp_zero(resList, resBufLen);
    NdisMQueryAdapterResources(&st, WrapperConfigurationContext, resList, &resBufLen);
    if (st == NDIS_STATUS_RESOURCES && resBufLen > 512u && resBufLen <= 4096u) {
        NdisFreeMemory(resList, 512u, 0u);
        resList = NULL;
        st = NdisAllocateMemoryWithTag((PVOID *)&resList, resBufLen, GXPNET_TAG);
        if (st == NDIS_STATUS_SUCCESS && resList != NULL) {
            gxp_zero(resList, resBufLen);
            NdisMQueryAdapterResources(&st, WrapperConfigurationContext, resList, &resBufLen);
        }
    }
    if (st != NDIS_STATUS_SUCCESS || resList == NULL) {
        if (resList != NULL) {
            NdisFreeMemory(resList, resBufLen, 0u);
        }
        gxp_free_adapter(a);
        return NDIS_STATUS_RESOURCES;
    }

    for (i = 0u; i < resList->Count; ++i) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = &resList->PartialDescriptors[i];
        if (d->Type == CmResourceTypePort && !foundPort && d->u.Port.Length >= 32u) {
            foundPort = TRUE;
            portStart = (UINT)d->u.Port.Start.LowPart;
            portLen = d->u.Port.Length;
        } else if (d->Type == CmResourceTypeMemory && !foundMem && d->u.Memory.Length >= 0x20000u) {
            foundMem = TRUE;
            memStart = d->u.Memory.Start;
            memLen = d->u.Memory.Length;
        } else if (d->Type == CmResourceTypeInterrupt && !foundIrq) {
            foundIrq = TRUE;
            irqVec = d->u.Interrupt.Vector;
            irqLvl = d->u.Interrupt.Level;
        }
    }
    NdisFreeMemory(resList, resBufLen, 0u);

    if (!foundIrq ||
        (nicKind == GXPNET_NIC_PCNET && !foundPort) ||
        (nicKind == GXPNET_NIC_E1000 && !foundMem)) {
        gxp_free_adapter(a);
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }

    /* 6. Map hardware register range */
    if (nicKind == GXPNET_NIC_PCNET) {
        st = NdisMRegisterIoPortRange(&a->IoPortBase, MiniportAdapterHandle, portStart, portLen);
        if (st != NDIS_STATUS_SUCCESS) {
            gxp_free_adapter(a);
            return st;
        }
        a->IoPortStart = portStart;
        a->IoPortLen = portLen;
        a->IoRegistered = TRUE;

        for (i = 0u; i < 6u; ++i) {
            a->PermMac[i] = pcnet_in8(a, i);
        }
    } else {
        st = NdisMMapIoSpace((PVOID *)&a->MmioBase, MiniportAdapterHandle, memStart, memLen);
        if (st != NDIS_STATUS_SUCCESS || a->MmioBase == NULL) {
            gxp_free_adapter(a);
            return (st != NDIS_STATUS_SUCCESS) ? st : NDIS_STATUS_RESOURCES;
        }
        a->MmioLen = memLen;
        a->MmioMapped = TRUE;
        e1000_read_mac(a, a->PermMac);
    }

    if (!gxp_mac_valid(a->PermMac)) {
        gxp_free_adapter(a);
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }
    gxp_copy(a->CurrMac, a->PermMac, 6u);

    /* Respect optional registry NetworkAddress override */
    NdisOpenConfiguration(&st, &cfgHandle, WrapperConfigurationContext);
    if (st == NDIS_STATUS_SUCCESS && cfgHandle != NULL) {
        PVOID netAddr = NULL;
        UINT netAddrLen = 0u;
        NdisReadNetworkAddress(&st, &netAddr, &netAddrLen, cfgHandle);
        if (st == NDIS_STATUS_SUCCESS && netAddr != NULL && netAddrLen == 6u &&
            gxp_mac_valid((const UCHAR *)netAddr)) {
            gxp_copy(a->CurrMac, netAddr, 6u);
        }
        NdisCloseConfiguration(cfgHandle);
    }

    /* 7. Allocate 32-bit DMA adapter & contiguous shared memory rings/buffers */
    st = NdisMAllocateMapRegisters(MiniportAdapterHandle, 0u, NDIS_DMA_32BITS, 1u, GXPNET_BUF_STRIDE);
    if (st != NDIS_STATUS_SUCCESS) {
        gxp_free_adapter(a);
        return st;
    }
    a->MapRegsAllocated = TRUE;

    NdisMAllocateSharedMemory(MiniportAdapterHandle, GXPNET_DMA_TOTAL, FALSE,
                              (PVOID *)&a->DmaVirt, &a->DmaPhys);
    if (a->DmaVirt == NULL) {
        gxp_free_adapter(a);
        return NDIS_STATUS_RESOURCES;
    }
    gxp_zero(a->DmaVirt, GXPNET_DMA_TOTAL);

    /* 8. Allocate pre-built NDIS RX packet & buffer pools */
    NdisAllocatePacketPool(&st, &a->RxPktPool, 4u, 4u * (UINT)sizeof(PVOID));
    if (st != NDIS_STATUS_SUCCESS) {
        gxp_free_adapter(a);
        return NDIS_STATUS_RESOURCES;
    }
    NdisAllocateBufferPool(&st, &a->RxBufPool, 4u);
    if (st != NDIS_STATUS_SUCCESS) {
        gxp_free_adapter(a);
        return NDIS_STATUS_RESOURCES;
    }
    NdisAllocatePacket(&st, &a->RxPkt, a->RxPktPool);
    if (st != NDIS_STATUS_SUCCESS || a->RxPkt == NULL) {
        gxp_free_adapter(a);
        return NDIS_STATUS_RESOURCES;
    }

    /* 9. Register shared level-triggered PCI interrupt before enabling hardware */
    a->IrqVector = irqVec;
    a->IrqLevel = irqLvl;
    st = NdisMRegisterInterrupt(&a->Interrupt, MiniportAdapterHandle,
                                irqVec, irqLvl, TRUE, TRUE,
                                NdisInterruptLevelSensitive);
    if (st != NDIS_STATUS_SUCCESS) {
        gxp_free_adapter(a);
        return st;
    }
    a->IrqRegistered = TRUE;

    /* 10. Start hardware controller */
    if (!((nicKind == GXPNET_NIC_PCNET) ? pcnet_hw_start(a) : e1000_hw_start(a))) {
        gxp_free_adapter(a);
        return NDIS_STATUS_FAILURE;
    }

    NdisMRegisterAdapterShutdownHandler(MiniportAdapterHandle, a, GxpNetShutdown);
    a->ShutdownRegistered = TRUE;

    a->LinkUp = gxp_hw_link(a);
    return NDIS_STATUS_SUCCESS;
}

/* Guarantee a genuine DIR64 base relocation entry on AMD64 PE32+ images. */
static const PVOID g_GxpNetRelocAnchor __attribute__((used)) = (PVOID)(ULONG_PTR)GxpNetInitialize;

NTSTATUS NTAPI
DriverEntry(IN PDRIVER_OBJECT DriverObject, IN PUNICODE_STRING RegistryPath)
{
    NDIS_HANDLE wrapper = NULL;
    NDIS51_MINIPORT_CHARACTERISTICS chars;
    NDIS_STATUS status;

    NdisInitializeWrapper(&wrapper, DriverObject, RegistryPath, NULL);
    if (wrapper == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    gxp_zero(&chars, (ULONG)sizeof(chars));
    chars.Ndis50.MajorNdisVersion        = 5u;
    chars.Ndis50.MinorNdisVersion        = 1u;
    chars.Ndis50.CheckForHangHandler     = GxpNetCheckForHang;
    chars.Ndis50.HaltHandler             = GxpNetHalt;
    chars.Ndis50.HandleInterruptHandler  = GxpNetHandleInterrupt;
    chars.Ndis50.InitializeHandler       = GxpNetInitialize;
    chars.Ndis50.ISRHandler              = GxpNetIsr;
    chars.Ndis50.QueryInformationHandler = GxpNetQueryInformation;
    chars.Ndis50.ResetHandler            = GxpNetReset;
    chars.Ndis50.SetInformationHandler   = GxpNetSetInformation;
    chars.Ndis50.ReturnPacketHandler     = GxpNetReturnPacket;
    chars.Ndis50.SendPacketsHandler      = GxpNetSendPackets;
    chars.CancelSendPacketsHandler       = GxpNetCancelSendPackets;
    chars.PnPEventNotifyHandler          = GxpNetPnPEventNotify;
    chars.AdapterShutdownHandler         = GxpNetShutdown;

    g_GxpNetNdis51 = TRUE;
    status = NdisMRegisterMiniport(wrapper, &chars, (UINT)sizeof(NDIS51_MINIPORT_CHARACTERISTICS));

#if !defined(_AMD64_) && !defined(__x86_64__)
    /* Windows 2000 SP4 supports NDIS 5.0; fall back cleanly on BAD_VERSION */
    if (status == NDIS_STATUS_BAD_VERSION) {
        chars.Ndis50.MinorNdisVersion = 0u;
        g_GxpNetNdis51 = FALSE;
        status = NdisMRegisterMiniport(wrapper, &chars.Ndis50,
                                       (UINT)sizeof(NDIS50_MINIPORT_CHARACTERISTICS));
    }
#endif

    if (status != NDIS_STATUS_SUCCESS) {
        NdisTerminateWrapper(wrapper, NULL);
        return (NTSTATUS)status;
    }
    return STATUS_SUCCESS;
}
