/* SPDX-License-Identifier: MIT */
#ifndef G9_BCM_PORT_PLATFORM_H
#define G9_BCM_PORT_PLATFORM_H

/*
 * External platform contract provided by the ARM64 Mu UEFI host application.
 *
 * Every function declared in this file is implemented by the host TU / UEFI
 * runtime and linked against the generated AppleBcmWifi*.obj + g9_bcm_runtime.obj.
 *
 * Fail-closed rules enforced across this boundary:
 *   - g9_random() MUST return 1 on cryptographic RNG success; any other return
 *     value causes BCryptGenRandom() to zero the buffer and refuse signed boot.
 *   - g9_config_read() / g9_config_write() MUST return the exact number of
 *     bytes transferred (e.g. 4 for a 32-bit PCI config access); any negative
 *     or short return fails closed with STATUS_DEVICE_NOT_READY.
 *   - g9_dma_map() MUST program real DART PTEs and invalidate the DART TLB
 *     before returning 1; never pass an untranslated PA unless DART truly maps
 *     it. Returning 0 fails closed.
 *   - g9_dma_unmap() MUST return 1 ONLY when DART PTE retraction and TLB
 *     invalidation have completed; returning 0 causes the adapter to
 *     intentionally LEAK the physical pages rather than call g9_dma_free().
 */

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * Caller-supplied base platform primitives
 * ========================================================================== */

void g9_delay_us(unsigned us);
unsigned long long g9_time_us(void);

void *g9_alloc(unsigned long long size);
void g9_free(void *ptr);

/* Returns 1 on success, 0 (or non-1) on failure. Must be cryptographic RNG
 * suitable for the 0x100-byte Broadcom signed-boot rTLV random seed. */
int g9_random(void *buf, unsigned len);

/* Formatted log sink. The adapter formats Windows kernel strings (including
 * %Iu, %Ix, %ws, %.3s) internally and emits pre-formatted strings via
 * g9_log("%s", buf). */
void g9_log(const char *fmt, ...);

/* PCI configuration space access for the Wi-Fi function (standard 0x00..0xff
 * and extended 0x100..0xfff where supported by the root complex).
 * Returns exact number of bytes read/written, or <= 0 / short count on error. */
int g9_config_read(unsigned offset, void *buf, unsigned len);
int g9_config_write(unsigned offset, const void *buf, unsigned len);

/* ==========================================================================
 * Caller-supplied DMA + Apple DART translation primitives
 * ========================================================================== */

/*
 * Allocate `size` bytes (always a positive multiple of 16384 = DART granule)
 * of physically contiguous, DMA-capable memory aligned to at least `align`
 * bytes (power of two, >= 16384), located strictly below the 42-bit DART PA
 * ceiling (0x40000000000ULL).
 *
 * Writes CPU virtual pointer to *va_out and physical address to *pa_out.
 * Returns 1 on success, 0 on failure.
 */
int g9_dma_alloc(unsigned long long size,
                 unsigned long long align,
                 void **va_out,
                 unsigned long long *pa_out);

/*
 * Free DMA memory previously returned by g9_dma_alloc().
 * Only invoked when either g9_dma_map() never installed live PTEs or
 * g9_dma_unmap() positively confirmed PTE retraction + TLB invalidation.
 */
void g9_dma_free(void *va,
                 unsigned long long pa,
                 unsigned long long size);

/*
 * Install DART page-table entries mapping physically contiguous [pa, pa + size)
 * (both 16 KiB aligned) into the Wi-Fi function's DART stream and flush the
 * DART TLB.
 *
 * Writes the resulting 16-KiB-aligned, non-zero, non-wrapping device-visible
 * IOVA to *iova_out. If the caller configured a DART IOVA partition via
 * AppleBcmWifiPortSetDartPartition(), the adapter additionally verifies that
 * [*iova_out, *iova_out + size) lies wholly inside that partition.
 *
 * Returns 1 on success, 0 on failure (fail closed).
 */
int g9_dma_map(unsigned long long pa,
               unsigned long long size,
               unsigned long long *iova_out);

/*
 * Retract DART PTEs for [iova, iova + size) and flush the DART TLB.
 * Returns 1 ONLY once PTE retraction and TLB invalidation are confirmed.
 * Returns 0 on timeout/failure (adapter intentionally leaks the arena pages).
 */
int g9_dma_unmap(unsigned long long iova,
                 unsigned long long size);

/*
 * DMA ordering / cache maintenance hooks called from
 * AppleBcmDartArenaWriteBarrier() and AppleBcmDartArenaReadBarrier().
 *
 *   va == NULL && size == 0 means full/global DMA synchronization.
 *   On I/O-coherent Apple Silicon PCIe root ports (dma-coherent), these may
 *   issue a full data synchronization barrier (dsb sy); on non-coherent
 *   mappings, clean (for_device) or invalidate (for_cpu) the cache lines.
 */
void g9_dma_sync_for_device(void *va, unsigned long long size);
void g9_dma_sync_for_cpu(void *va, unsigned long long size);

#ifdef __cplusplus
}
#endif

#endif /* G9_BCM_PORT_PLATFORM_H */
