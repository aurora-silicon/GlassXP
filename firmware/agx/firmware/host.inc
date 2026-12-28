/* SPDX-License-Identifier: MIT
 * Included once in the volatile J516c AuroraCsm host. All firmware services
 * run on its BSP, outside guest MMU execution. No host pointer crosses G9R1.
 */
static EFI_CPU_ARCH_PROTOCOL *G9GpuCpu;
static BOOLEAN G9GpuAdmitted;
extern int g9_hw_start (const UINT64 *ranges);
extern void g9_hw_stop (void);
extern void g9_hw_idle (void);

void g9_hw_log (const char *phase, UINT64 a, UINT64 b, UINT64 c) {
  DEBUG ((DEBUG_ERROR, "[G9AGX] %a %lx %lx %lx\r\n", phase, a, b, c));
}

void g9_hw_ta (const char *phase, UINT64 a, UINT64 b, UINT64 c) {
  DEBUG ((DEBUG_ERROR, "[G9TA] %a %lx %lx %lx\r\n", phase, a, b, c));
}

void g9_hw_batch (unsigned limit) {
  DEBUG ((DEBUG_ERROR, "[G9BATCH] limit=%u\r\n", limit));
}

void g9_hw_queue_stats (UINT64 draws, UINT64 wide, UINT64 polls, UINT64 longest) {
  DEBUG ((DEBUG_ERROR, "[G9QUEUE] commands=%lu wide=%lu polls=%lu peak_ticks=%lu\r\n",
          draws, wide, polls, longest));
}

void g9_hw_timing (UINT64 passes, UINT64 ticks, UINT64 copy, UINT64 bytes, UINT64 hz) {
  DEBUG ((DEBUG_ERROR, "[G9TATIME] passes=%lu submit_ticks=%lu copy_ticks=%lu bytes=%lu hz=%lu\r\n",
          passes, ticks, copy, bytes, hz));
}

void g9_hw_reuse (unsigned draw, UINT64 target, UINT64 texture) {
  DEBUG ((DEBUG_ERROR, "[G9UPLOAD] %u %lu %lu\r\n", draw, target, texture));
}

void g9_hw_stats (UINT64 jobs, UINT64 draws, UINT64 groups, UINT64 bytes, UINT64 ticks) {
  DEBUG ((DEBUG_ERROR, "[G9GROUP] jobs=%lu draws=%lu groups=%lu bytes=%lu ticks=%lu\r\n",
          jobs, draws, groups, bytes, ticks));
}

void g9_hw_delay (unsigned us) { MicroSecondDelay (us); }

static BOOLEAN G9GpuProp (const char *node, const char *name, UINT64 *v, UINTN bytes) {
  UINTN size = 0;
  const VOID *p = dt_get_prop (node, name, &size);
  if (p == NULL || size != bytes || bytes > sizeof (*v)) return FALSE;
  *v = 0;
  CopyMem (v, p, bytes);
  return TRUE;
}

/* Check that the EL1 translation really resolves to the advertised IPA.
 * PAR_EL1 on an AT S1E1 operation reports the stage-one output at EL1.
 * Only the identity-mapped Aura profile is supported. */
static BOOLEAN G9GpuMapped (UINT64 pa, UINT64 length, BOOLEAN writable, BOOLEAN nc, BOOLEAN allowMissing) {
  if (!length || ((pa|length) & 4095) || pa + length < pa) return FALSE;
  for (UINT64 p = pa; p < pa + length; p += 4096) {
    UINT64 par;
    if (writable)
      __asm__ volatile ("at s1e1w, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(p) : "memory");
    else
      __asm__ volatile ("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(p) : "memory");
    // Only an absent translation can be created. Never override an
    // access flag, read-only mapping, nonidentity alias or other fault.
    if (allowMissing && (par & 1) && ((par >> 3) & 15) == 1) continue;
    if ((par & 1) || (par & 0x0000fffffffff000ULL) != p || (nc && (par >> 56) != 0x44)) {
      g9_hw_log ("mapping-failed", p, par, nc);
      return FALSE;
    }
    if (allowMissing && writable && (par >> 56) == 0xff)
      WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)p, 4096);
  }
  return TRUE;
}

int g9_hw_overlap (void *unused, UINT64 base, UINT64 size) {
  UINTN bytes = 0, key = 0, stride = 0;
  UINT32 version = 0;
  EFI_MEMORY_DESCRIPTOR *map;
  int conflict = 1;
  (void)unused;
  if (gBS->GetMemoryMap (&bytes, NULL, &key, &stride, &version) != EFI_BUFFER_TOO_SMALL ||
      stride < sizeof (EFI_MEMORY_DESCRIPTOR) || bytes > 0x400000) return 1;
  bytes += 8 * stride;
  map = AllocatePool (bytes);
  if (map == NULL) return 1;
  if (!EFI_ERROR (gBS->GetMemoryMap (&bytes, map, &key, &stride, &version)) && stride && bytes % stride == 0) {
    conflict = 0;
    for (UINTN offset = 0; offset < bytes; offset += stride) {
      EFI_MEMORY_DESCRIPTOR *m = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)map + offset);
      if (base < m->PhysicalStart + (m->NumberOfPages << EFI_PAGE_SHIFT) &&
          m->PhysicalStart < base + size && m->Type != EfiReservedMemoryType &&
          m->Type != EfiMemoryMappedIO) {
        g9_hw_log ("ram-overlap", base, size, m->Type);
        conflict = 1;
        break;
      }
    }
  }
  FreePool (map);
  return conflict;
}

int g9_hw_map (UINT64 base, UINT64 bytes, unsigned access) {
  if (!G9GpuCpu || !G9GpuMapped (base, bytes, access != 0, FALSE, access == 0 || access == 2)) return -1;
  if (access == 1) return 0;
  // Validated iBoot carveouts can be entirely outside the Mu DRAM map.
  // Map firmware text read-only. Never access the firmware DATA segment.
  UINT64 attrs = EFI_MEMORY_WC | EFI_MEMORY_XP | (access == 0 ? EFI_MEMORY_RO : 0);
  EFI_STATUS st = G9GpuCpu->SetMemoryAttributes (G9GpuCpu, base, bytes, attrs);
  if (EFI_ERROR (st) || !G9GpuMapped (base, bytes, access != 0, TRUE, FALSE)) {
    g9_hw_log ("wc-failed", base, bytes, st);
    return -1;
  }
  if (access != 0) InvalidateDataCacheRange ((VOID *)(UINTN)base, bytes);
  return 0;
}

UINT64 g9_hw_reserve (UINT64 bytes, UINT64 cached) {
  if (!bytes || ((bytes | cached) & 0x3fff) || bytes > (2048ULL << 20) || cached >= bytes) return 0;
  VOID *pool = AllocateAlignedReservedPages (EFI_SIZE_TO_PAGES (bytes), 0x4000);
  if (pool == NULL) return 0;
  UINT64 pa = (UINTN)pool;
  if ((pa & 0x3fff) || pa < (1ULL << 40) || pa > (1ULL << 42) - bytes) return 0;
  ZeroMem (pool, bytes);
  // Keep the CPU-only job state in the cached tail, outside the DMA arena.
  bytes -= cached;
  WriteBackInvalidateDataCacheRange (pool, bytes);
  if (g9_hw_map (pa, bytes, 3)) return 0;
  return pa;
}

static VOID G9GpuStart (UEFI_CSM_HOST_CTX *H) {
  UINT64 r[21] = {0};
  struct { UINT64 phys, virt, remap; UINT32 size, flags; } seg;
  UINTN len = 0;
  const VOID *segments;
  dt_node_t *sgx, *asc;
  if (H->NumVcpus != 1 || !H->RamDiskHdd || H->UsbHddBlk ||
      EFI_ERROR (gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&G9GpuCpu)) ||
      !G9GpuCpu) { g9_hw_log ("profile-refused", H->NumVcpus, H->RamDiskHdd != NULL, 0); return; }
  sgx = dt_get ("/arm-io/sgx");
  asc = dt_get ("/arm-io/gfx-asc");
  if (!sgx || !asc || !G9GpuProp ("/chosen", "chip-id", r, 4) ||
      !G9GpuProp ("/chosen", "board-id", r+1, 4) || r[0] != 0x6031 || r[1] != 0x46 ||
      dt_node_reg (sgx, 0, r+2, r+3) || dt_node_reg (asc, 0, r+4, r+5)) {
    g9_hw_log ("identity-refused", r[0], r[1], 0); return;
  }
  // T6031 firmware identities from Aura's G15C image table. The two
  // revisions have different InitData layouts, despite identical sizes.
  static CONST CHAR8 Uuids[][37] = {
    "87E2E970-B383-304E-BE0A-9D6888A8379B", "72FEEEBD-EBEE-3556-99FE-9CF5922235F2",
    "8F3FAA9A-E9D9-3C62-A89C-017299736C0E", "EB1A4C78-9AB9-36E9-93E7-E43A4A324BC1"
  };
  const VOID *uuid = dt_get_prop ("/arm-io/gfx-asc/iop-gfx-nub0", "uuid", &len);
  if (uuid && len == sizeof (Uuids[0])) {
    for (UINTN i = 0; i < ARRAY_SIZE (Uuids); ++i)
      if (CompareMem (uuid, Uuids[i], len) == 0) r[20] = i < 2 ? 41 : 60;
  }
  if (!r[20]) { g9_hw_log ("unsupported-image", 0, 0, 0); return; }
  if (r[3] > 0x2000000) r[3] = 0x2000000;
  if (r[5] > 0 && r[5] <= 0x6c000) r[5] = (r[5]+0x3fff)&~0x3fffULL;
  g9_hw_log ("windows", r[2], r[4], r[5]);
#define G9_REGION(i, prefix) do { \
  if (!G9GpuProp ("/arm-io/sgx", prefix "-base", &r[6+(i)*2], 8) || \
      !G9GpuProp ("/arm-io/sgx", prefix "-size", &r[7+(i)*2], 8)) { \
    g9_hw_log ("adt-refused", i, 0, 0); return; } \
  } while (0)
  G9_REGION (0, "gfx-handoff");
  G9_REGION (1, "gpu-region");
  G9_REGION (2, "gfx-shared-region");
  G9_REGION (3, "gfx-shared-l2-region");
  G9_REGION (5, "gfx-data");
  G9_REGION (6, "gfx-data-shared-ro");
#undef G9_REGION
  segments = dt_get_prop ("/arm-io/gfx-asc", "segment-ranges", &len);
  if (!segments || len < sizeof (seg)) { g9_hw_log ("segments-refused", len, 0, 0); return; }
  CopyMem (&seg, segments, sizeof (seg));
  r[14] = seg.phys;
  r[15] = seg.size;
  G9GpuAdmitted = (g9_hw_start (r) == 0);
  g9_hw_log ("admitted", G9GpuAdmitted, 0, 0);
}
