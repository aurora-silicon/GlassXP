// SPDX-License-Identifier: MIT
// Offline NT 5 scanout. The BSP owns the x86 CPU, all firmware services,
// the panel, AGX, the shadow and all device accesses. Workers read only
// stable, cached RAM between dispatch and join. Never pass a GOP address.
#define GXP_ROWS 2234u
#define GXP_IDLE 0u
#define GXP_DIFF 1u
#define GXP_STOP 2u
#define GXP_AFF_MASK 0xff00ffffffULL

typedef struct {
  UINT32 Command;
  UINT32 Online;
  UINT64 Affinity;
  UINT64 Jobs;
  CONST UINT32 *Pixels;
  CONST UINT32 *Shadow;
  UINT32 W, Pitch, Top, Bottom;
} GXP_SLICE;

typedef struct {
  UINT16 First, Limit;
} GXP_SPAN;

STATIC GXP_SLICE GxpSlices[GXP_WORKERS + 1];
STATIC GXP_SPAN GxpSpans[GXP_ROWS];
STATIC UINT32 GxpCount;
STATIC UINT32 GxpStarted;
STATIC BOOLEAN GxpCloneFailed;
STATIC CSM_MACHINE *GxpDisplay;
STATIC UINT64 GxpScans, GxpRowPixels, GxpSpanPixels, GxpScanNs;
STATIC UINT64 GxpCheckedRows, GxpBadRows;

STATIC INT64 GxpAffinity (UINT64 Cpu) {
  register UINT64 X0 __asm__ ("x0") = 0xc4000004ULL; // PSCI AFFINITY_INFO64
  register UINT64 X1 __asm__ ("x1") = Cpu;
  register UINT64 X2 __asm__ ("x2") = 0;
  __asm__ volatile ("smc #0" : "+r"(X0), "+r"(X1), "+r"(X2)
                    : : "x3", "x4", "x5", "x6", "x7", "memory");
  return (INT64)X0;
}

STATIC VOID GxpSelect (UEFI_CSM_HOST_CTX *H, UINT64 N) {
  UINT64 Bsp;
  __asm__ volatile ("mrs %0, mpidr_el1" : "=r"(Bsp));
  Bsp &= GXP_AFF_MASK;
  for (UINT32 I = 0; I < N && I < 64 && GxpCount < GXP_WORKERS; ++I) {
    UINT64 Cpu, Meta;
    UINT64 Need = AURORA_CSM_CPU_META_ALIVE | AURORA_CSM_CPU_META_PCORE;
    if (!EnumAuraCsmCpu (I, &Cpu, &Meta)) break;
    Cpu &= GXP_AFF_MASK;
    if (Cpu == Bsp || ((Cpu ^ Bsp) & ~0xffULL) != 0 ||
        (Meta & Need) != Need || GxpAffinity (Cpu) != 1) continue;
    UINT32 J = 1;
    while (J <= GxpCount && H->ApMpidrs[J] != Cpu) ++J;
    if (J > GxpCount) H->ApMpidrs[++GxpCount] = Cpu;
  }
  DEBUG ((DEBUG_ERROR, "[GXPSCAN] candidates=%u bsp=%lx vcpus=1\r\n", GxpCount, Bsp));
}

STATIC BOOLEAN GxpEqual8 (CONST UINT32 *A, CONST UINT32 *B) {
  UINT32 D = 0;
  for (UINT32 I = 0; I < 8; ++I) D |= A[I] ^ B[I];
  return D == 0;
}

STATIC VOID GxpDiff (GXP_SLICE *S) {
  for (UINT32 Y = S->Top; Y < S->Bottom; ++Y) {
    CONST UINT32 *A = S->Pixels + (UINTN)Y * S->Pitch;
    CONST UINT32 *B = S->Shadow + (UINTN)Y * S->W;
    UINT32 L = 0, R = S->W;
    while (R - L >= 8 && GxpEqual8 (A + L, B + L)) L += 8;
    while (L < R && A[L] == B[L]) ++L;
    while (R - L >= 8 && GxpEqual8 (A + R - 8, B + R - 8)) R -= 8;
    while (L < R && A[R - 1] == B[R - 1]) --R;
    GxpSpans[Y].First = (UINT16)L;
    GxpSpans[Y].Limit = (UINT16)R;
  }
  S->Jobs++;
}

STATIC VOID GxpWorker (UEFI_AP_BOOT_BLOCK *Blk) {
  GXP_SLICE *S = &GxpSlices[Blk->VcpuId];
  UINT64 Id, Pfr0;
  // Follow Mu's AP entry policy before scanning guest-controlled data.
  __asm__ volatile ("mrs %0, id_aa64pfr0_el1" : "=r"(Pfr0));
  if ((Pfr0 >> 48) & 15u)
    __asm__ volatile ("msr S3_3_C4_C2_5, %0\n\tisb" : : "r"(1ULL << 24));
  __asm__ volatile ("mrs %0, mpidr_el1" : "=r"(Id));
  S->Affinity = Id & GXP_AFF_MASK;
  __atomic_store_n (&S->Online, 1u, __ATOMIC_RELEASE);
  for (;;) {
    UINT32 Cmd = __atomic_load_n (&S->Command, __ATOMIC_ACQUIRE);
    if (Cmd == GXP_STOP) return; // trampoline calls PSCI CPU_OFF
    if (Cmd == GXP_IDLE) {
      __asm__ volatile ("wfe" : : : "memory");
      continue;
    }
    GxpDiff (S);
    // Don't overwrite a stop requested during a timed-out dispatch.
    UINT32 Expected = GXP_DIFF;
    __atomic_compare_exchange_n (&S->Command, &Expected, GXP_IDLE, FALSE,
                                 __ATOMIC_RELEASE, __ATOMIC_RELAXED);
  }
}

STATIC VOID CloseLegacyPower (UEFI_CSM_HOST_CTX *H);

STATIC VOID GxpPark (UEFI_CSM_HOST_CTX *H) {
  for (UINT32 V = 1; V <= GxpStarted; ++V)
    __atomic_store_n (&GxpSlices[V].Command, GXP_STOP, __ATOMIC_RELEASE);
  __asm__ volatile ("dsb ish\n\tsev" : : : "memory");
  for (UINT32 V = 1; V <= GxpStarted; ++V) {
    UINT64 Deadline = UefiNowNs (H) + 500000000ULL;
    while (GxpAffinity (H->ApMpidrs[V]) != 1) {
      if (UefiNowNs (H) >= Deadline) {
        // No reuse of RAM, stack, or tables if a CPU might still be active.
        DEBUG ((DEBUG_ERROR, "[GXPSCAN] park failure, stopping\r\n"));
        CloseLegacyPower (H);
        gRT->ResetSystem (EfiResetShutdown, EFI_DEVICE_ERROR, 0, NULL);
        CpuDeadLoop ();
      }
      gBS->Stall (50);
    }
    DEBUG ((DEBUG_ERROR, "[GXPSCAN] parked=%lx jobs=%Lu\r\n",
            GxpSlices[V].Affinity, GxpSlices[V].Jobs));
  }
  GxpStarted = GxpCount = 0;
}

STATIC BOOLEAN GxpReady (UEFI_CSM_HOST_CTX *H, UINT32 V, INT64 Status) {
  GXP_SLICE *S = &GxpSlices[V];
  // A failed PSCI handoff may be ON_PENDING. Include it in the join.
  GxpStarted = V;
  UINT64 Deadline = UefiNowNs (H) + 500000000ULL;
  while (!Status && !__atomic_load_n (&S->Online, __ATOMIC_ACQUIRE) &&
         UefiNowNs (H) < Deadline) __asm__ volatile ("yield");
  if (Status || !__atomic_load_n (&S->Online, __ATOMIC_ACQUIRE) ||
      S->Affinity != H->ApMpidrs[V]) {
    DEBUG ((DEBUG_ERROR, "[GXPSCAN] worker unavailable status=%ld\r\n", Status));
    GxpPark (H);
    return FALSE;
  }
  DEBUG ((DEBUG_ERROR, "[GXPSCAN] pcore=%lx online=1\r\n", S->Affinity));
  return TRUE;
}
