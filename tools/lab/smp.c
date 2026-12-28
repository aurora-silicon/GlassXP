// SPDX-License-Identifier: MIT
/*
 * Freestanding NT 5 user-space SMP CPU probe shared between:
 *  - GXPSMP.EXE   (i386 PE32,  subsystem 5.0, OS 5.0): Windows 2000 Pro SP4
 *                 (NT 5.0) and Windows XP Pro SP3 (NT 5.1), 1..32 CPUs.
 *  - GXPSMP64.EXE (AMD64 PE32+, subsystem 5.2, OS 5.2): Windows XP Pro x64
 *                 Edition SP2 (NT 5.2 Workstation), 1..64 CPUs incl. CPU63.
 *
 * - Zero CRT, zero libgcc, zero Ring-3 port I/O, zero network, zero arbitrary
 *   commands, zero raw host/guest/CPU identifiers.
 * - Accepts strictly one decimal target processor count in 1..32 (i386) or
 *   1..64 (AMD64).
 * - Verifies target NT5 OS version, native processor architecture,
 *   GetSystemInfo processor count, and full native-width GetProcessAffinityMask
 *   coverage (32-bit mask on i386; 64-bit mask up to bit 63 / CPU63 on AMD64).
 * - Creates one native thread per logical processor (CREATE_SUSPENDED), pins
 *   each to ((smp_mask_t)1u << i) with SetThreadAffinityMask before resuming,
 *   releases via an unnamed event, executes deterministic per-thread checks,
 *   stack checks, atomic increment counters, atomic compare-exchange unique
 *   masks (32-bit KERNEL32!Interlocked* on i386; inline 32/64-bit LOCK
 *   primitives on AMD64), and CPUID leaf 1 Initial APIC ID stability/uniqueness
 *   (required unique on target 2..SMP_MAX_CPUS) across time-sliced
 *   Sleep(1)/Sleep(0) yields, with bounded timeout failing closed.
 * - Reports strict numeric evidence via C:\GXP\NAME.STA files using
 *   desktop.c's exact GXPN5V1 format (0..99) with CREATE_NEW,
 *   FILE_FLAG_WRITE_THROUGH, and FlushFileBuffers:
 *     smpcount, smpwork, smpids, and smp (0 on pass, distinct code on fail).
 */
#define WIN32_LEAN_AND_MEAN
#if defined(__x86_64__) || defined(_M_AMD64)
#define GXP_SMP_ARCH64 1
#define WINVER 0x0502
#define _WIN32_WINNT 0x0502
#else
#define GXP_SMP_ARCH64 0
#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#endif
#include <windows.h>

#if GXP_SMP_ARCH64
typedef ULONG_PTR smp_mask_t;
#else
typedef DWORD smp_mask_t;
#endif

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFFu)
#endif
#ifndef ERROR_FILE_NOT_FOUND
#define ERROR_FILE_NOT_FOUND 2u
#endif
#ifndef PROCESSOR_ARCHITECTURE_INTEL
#define PROCESSOR_ARCHITECTURE_INTEL 0u
#endif
#ifndef PROCESSOR_ARCHITECTURE_AMD64
#define PROCESSOR_ARCHITECTURE_AMD64 9u
#endif
#ifndef VER_NT_WORKSTATION
#define VER_NT_WORKSTATION 1u
#endif
#ifndef MAXIMUM_WAIT_OBJECTS
#define MAXIMUM_WAIT_OBJECTS 64u
#endif

#define SMP_MIN_CPUS             1u
#if GXP_SMP_ARCH64
#define SMP_MAX_CPUS             64u
#define SMP_EXPECTED_ARCH        PROCESSOR_ARCHITECTURE_AMD64
#else
#define SMP_MAX_CPUS             32u
#define SMP_EXPECTED_ARCH        PROCESSOR_ARCHITECTURE_INTEL
#endif
#define SMP_WORKER_STACK_BYTES   65536u
#define SMP_WORKER_TIMEOUT_MS    30000u
#define SMP_ABORT_WAIT_MS        3000u
#define SMP_TERM_WAIT_MS         250u
#define SMP_PHASE_ROUNDS         256u
#define SMP_PHASE_INTERLOCKED    128u
#define SMP_TOTAL_INTERLOCKED    (SMP_PHASE_INTERLOCKED * 2u)
#define SMP_STACK_WORDS          16u
#define SMP_MAX_STA_CODE         99u

#define STA_DIR_PATH             "C:\\GXP"
#define STA_COUNT_PATH           "C:\\GXP\\smpcount.STA"
#define STA_WORK_PATH            "C:\\GXP\\smpwork.STA"
#define STA_IDS_PATH             "C:\\GXP\\smpids.STA"
#define STA_MAIN_PATH            "C:\\GXP\\smp.STA"

/* --- Architecture-appropriate atomic primitives (zero CRT / zero libgcc) --- */

#if defined(GXP_SMP_HOST_TEST)
static LONG atomic_inc32(volatile LONG *p) {
    return InterlockedIncrement(p);
}

static LONG atomic_xchg32(volatile LONG *p, LONG val) {
    return InterlockedExchange(p, val);
}

static smp_mask_t atomic_cas_mask(volatile smp_mask_t *p,
                                  smp_mask_t exchange,
                                  smp_mask_t comparand) {
#if GXP_SMP_ARCH64
    return (smp_mask_t)InterlockedCompareExchange64((volatile LONG64 *)p,
                                                    (LONG64)exchange,
                                                    (LONG64)comparand);
#else
    return (smp_mask_t)InterlockedCompareExchange((volatile LONG *)p,
                                                  (LONG)exchange,
                                                  (LONG)comparand);
#endif
}
#elif defined(__x86_64__)
/*
 * 64-bit KERNEL32.DLL on Windows XP x64 SP2 does not export
 * InterlockedIncrement/Exchange/CompareExchange/CompareExchange64; Win64
 * implements them as inline LOCK instructions. Emit baseline x86-64 LOCK
 * primitives directly so PE32+ links with -nostdlib and zero libgcc.
 */
static LONG atomic_inc32(volatile LONG *p) {
    LONG delta = 1;
    __asm__ __volatile__ (
        "lock; xaddl %0, %1"
        : "+r"(delta), "+m"(*p)
        :
        : "memory", "cc"
    );
    return delta + 1;
}

static LONG atomic_xchg32(volatile LONG *p, LONG val) {
    __asm__ __volatile__ (
        "xchgl %0, %1"
        : "+r"(val), "+m"(*p)
        :
        : "memory"
    );
    return val;
}

static smp_mask_t atomic_cas_mask(volatile smp_mask_t *p,
                                  smp_mask_t exchange,
                                  smp_mask_t comparand) {
    smp_mask_t prev = comparand;
    __asm__ __volatile__ (
        "lock; cmpxchgq %2, %1"
        : "+a"(prev), "+m"(*p)
        : "r"(exchange)
        : "memory", "cc"
    );
    return prev;
}
#elif defined(__i386__)
/*
 * MinGW-w64 redirects Interlocked* macros to compiler __sync_* builtins, which
 * lower to libgcc calls on -march=i386 under -nostdlib. Import the real NT5
 * KERNEL32.DLL stdcall entrypoints directly instead.
 */
#undef InterlockedIncrement
#undef InterlockedExchange
#undef InterlockedCompareExchange
WINBASEAPI LONG WINAPI InterlockedIncrement(LONG volatile *lpAddend);
WINBASEAPI LONG WINAPI InterlockedExchange(LONG volatile *Target, LONG Value);
WINBASEAPI LONG WINAPI InterlockedCompareExchange(LONG volatile *Destination,
                                                  LONG Exchange,
                                                  LONG Comperand);

static LONG atomic_inc32(volatile LONG *p) {
    return InterlockedIncrement(p);
}

static LONG atomic_xchg32(volatile LONG *p, LONG val) {
    return InterlockedExchange(p, val);
}

static smp_mask_t atomic_cas_mask(volatile smp_mask_t *p,
                                  smp_mask_t exchange,
                                  smp_mask_t comparand) {
    return (smp_mask_t)InterlockedCompareExchange((volatile LONG *)p,
                                                  (LONG)exchange,
                                                  (LONG)comparand);
}
#else
#error "GXPSMP requires an i386 or x86_64 target"
#endif

/* Deterministic exit codes: 0 on full pass, 10..64 on failure (all 0..99). */
enum {
    RC_OK                        = 0,

    /* 10..13: OS, arguments, and C:\GXP status pre-flight */
    RC_BAD_OS                    = 10,
    RC_BAD_ARGS                  = 11,
    RC_NO_STA_DIR                = 12,
    RC_STA_EXISTS                = 13,

    /* 20..24: System processor count and full process affinity */
    RC_BAD_ARCH                  = 20,
    RC_CPU_COUNT_MISMATCH        = 21,
    RC_AFFINITY_QUERY            = 22,
    RC_SYS_AFFINITY_MISMATCH     = 23,
    RC_PROC_AFFINITY_RESTRICTED  = 24,

    /* 30..36: Worker thread creation, pinning, signaling, and bounded wait */
    RC_EVENT_CREATE              = 30,
    RC_THREAD_CREATE             = 31,
    RC_THREAD_AFFINITY           = 32,
    RC_THREAD_RESUME             = 33,
    RC_EVENT_SIGNAL              = 34,
    RC_WAIT_TIMEOUT              = 35,
    RC_WAIT_FAIL                 = 36,

    /* 40..45: Worker verification, deterministic math, and Interlocked checks */
    RC_WORKER_EXIT               = 40,
    RC_WORKER_AFFINITY_DRIFT     = 41,
    RC_WORKER_BAD_DIGEST         = 42,
    RC_WORKER_DUP_TID            = 43,
    RC_INTERLOCKED_COUNT         = 44,
    RC_INTERLOCKED_MASK          = 45,

    /* 50..52: CPUID leaf 1 and Initial APIC ID stability / uniqueness */
    RC_NO_CPUID                  = 50,
    RC_APIC_DRIFT                = 51,
    RC_APIC_NOT_UNIQUE           = 52,

    /* 60..64: Teardown and write-through status file flush */
    RC_CLEANUP_FAIL              = 60,
    RC_STA_WRITE                 = 64
};

/* Per-worker thread status codes returned from worker_proc. */
enum {
    WST_OK              = 0,
    WST_PENDING         = 1,
    WST_ABORTED         = 2,
    WST_TIMEOUT         = 3,
    WST_AFFINITY_DRIFT  = 4,
    WST_NO_CPUID        = 5,
    WST_APIC_DRIFT      = 6,
    WST_BAD_SEQ         = 7,
    WST_DUP_MASK        = 8,
    WST_BAD_DIGEST      = 9
};

/* Cache-line padded per-worker state stored in static BSS (avoids false sharing). */
typedef struct {
    smp_mask_t expected_mask;
    DWORD index;
    DWORD expected_digest;
    DWORD observed_tid;
    DWORD arrival_seq;
    DWORD digest;
    DWORD apic_id;
    DWORD cpuid_ok;
    DWORD mask_claimed;
    DWORD done_claimed;
    volatile LONG status;
#if GXP_SMP_ARCH64
    DWORD pad[4];
#else
    DWORD pad[5];
#endif
} WorkerSlot;

/* Compile-time ABI and wait-limit guards (zero runtime overhead). */
typedef char gxp_assert_mask_width[(sizeof(smp_mask_t) == sizeof(DWORD_PTR)) ? 1 : -1];
typedef char gxp_assert_mask_bits[(sizeof(smp_mask_t) * 8u == SMP_MAX_CPUS) ? 1 : -1];
typedef char gxp_assert_wait_limit[(SMP_MAX_CPUS <= MAXIMUM_WAIT_OBJECTS) ? 1 : -1];
typedef char gxp_assert_worker_slot[(sizeof(WorkerSlot) == 64u) ? 1 : -1];

/* Non-zero initialized writable word guarantees non-zero PE32 BaseOfData. */
static volatile DWORD g_data_anchor = 0x534D5031u;

/* Static BSS globals keep per-function stack frames well below 4 KiB. */
#if defined(__GNUC__)
static WorkerSlot g_workers[SMP_MAX_CPUS] __attribute__((aligned(64)));
#else
static WorkerSlot g_workers[SMP_MAX_CPUS];
#endif
static HANDLE g_threads[SMP_MAX_CPUS];
static DWORD g_thread_ids[SMP_MAX_CPUS];
static HANDLE g_start_event;
static DWORD g_target;

static volatile LONG g_abort_flag;
static volatile LONG g_arrival_count;
static volatile LONG g_completed_count;
static volatile LONG g_shared_counter;
static volatile smp_mask_t g_unique_mask;
static volatile smp_mask_t g_done_mask;

/* --- Freestanding memory, bit, and formatting helpers (no CRT / libgcc) --- */

static void zero_bytes(void *dst, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)dst;
    while (len--) {
        *p++ = 0u;
    }
}

static int is_hspace(char c) {
    return (c == ' ' || c == '\t');
}

static smp_mask_t cpu_bit_mask(DWORD cpu_idx) {
    return ((smp_mask_t)1u) << cpu_idx;
}

static smp_mask_t expected_mask_for_count(DWORD count) {
    if (count == 0u) {
        return (smp_mask_t)0u;
    }
    if (count >= SMP_MAX_CPUS) {
        return ~(smp_mask_t)0u;
    }
    return (((smp_mask_t)1u) << count) - (smp_mask_t)1u;
}

static DWORD popcount32(DWORD v) {
    DWORD n = 0u;
    while (v != 0u) {
        v &= (v - 1u);
        n++;
    }
    return n;
}

static DWORD popcount_mask(smp_mask_t v) {
    DWORD n = 0u;
    while (v != (smp_mask_t)0u) {
        v &= (v - (smp_mask_t)1u);
        n++;
    }
    return n;
}

static DWORD append_str(char *dst, DWORD cap, DWORD pos, const char *src) {
    while (*src && pos + 1u < cap) {
        dst[pos++] = *src++;
    }
    if (cap > 0u) {
        dst[pos] = '\0';
    }
    return pos;
}

static DWORD append_u32(char *dst, DWORD cap, DWORD pos, DWORD val) {
    char rev[12];
    DWORD n = 0u;
    if (val == 0u) {
        if (pos + 1u < cap) {
            dst[pos++] = '0';
            dst[pos] = '\0';
        }
        return pos;
    }
    while (val > 0u && n < 10u) {
        rev[n++] = (char)('0' + (val % 10u));
        val /= 10u;
    }
    while (n > 0u && pos + 1u < cap) {
        dst[pos++] = rev[--n];
    }
    if (cap > 0u) {
        dst[pos] = '\0';
    }
    return pos;
}

/* --- Allowlisted numeric-only stdout helpers --- */

static void out_raw(const char *buf, DWORD len) {
    HANDLE hOut;
    DWORD written = 0u;
    if (len == 0u) {
        return;
    }
    hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != NULL && hOut != INVALID_HANDLE_VALUE) {
        WriteFile(hOut, buf, len, &written, NULL);
    }
}

static void out_kv_u32(const char *key, DWORD val) {
    char line[64];
    DWORD n = 0u;
    n = append_str(line, (DWORD)sizeof(line), n, key);
    n = append_str(line, (DWORD)sizeof(line), n, "=");
    n = append_u32(line, (DWORD)sizeof(line), n, val);
    n = append_str(line, (DWORD)sizeof(line), n, "\r\n");
    out_raw(line, n);
}

/* --- Strict CLI parsing: accept only single decimal count 1..SMP_MAX_CPUS --- */

static int parse_target_arg(DWORD *out_target) {
    const char *p = GetCommandLineA();
    DWORD val = 0u;
    DWORD digits = 0u;

    *out_target = 0u;
    if (!p) {
        return 0;
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (*p == '\0') {
        return 0;
    }
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            p++;
        }
        if (*p != '"') {
            return 0;
        }
        p++;
    } else {
        while (*p && !is_hspace(*p)) {
            p++;
        }
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (*p == '\0') {
        return 0;
    }
    /* Reject leading zero, signs, and non-decimal tokens. */
    if (*p < '1' || *p > '9') {
        return 0;
    }
    while (*p >= '0' && *p <= '9') {
        if (digits >= 2u) {
            return 0;
        }
        val = (val * 10u) + (DWORD)(*p - '0');
        digits++;
        p++;
    }
    if (*p != '\0' && !is_hspace(*p)) {
        return 0;
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (*p != '\0') {
        return 0;
    }
    if (val < SMP_MIN_CPUS || val > SMP_MAX_CPUS) {
        return 0;
    }
    *out_target = val;
    return 1;
}

/* --- C:\GXP\NAME.STA helpers (exact desktop.c GXPN5V1 format) --- */

static int dir_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) &&
           ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0u);
}

static int path_is_absent(const char *path) {
    DWORD attr;
    SetLastError(0u);
    attr = GetFileAttributesA(path);
    if (attr != INVALID_FILE_ATTRIBUTES) {
        return 0;
    }
    return GetLastError() == ERROR_FILE_NOT_FOUND;
}

static int all_sta_absent(void) {
    return path_is_absent(STA_COUNT_PATH) &&
           path_is_absent(STA_WORK_PATH) &&
           path_is_absent(STA_IDS_PATH) &&
           path_is_absent(STA_MAIN_PATH);
}

static int write_sta_code(const char *path, const char *key, DWORD code) {
    char line[64];
    DWORD n = 0u;
    DWORD written = 0u;
    HANDLE file;
    int ok;

    if (code > SMP_MAX_STA_CODE) {
        return 0;
    }
    n = append_str(line, (DWORD)sizeof(line), n, "GXPN5V1 ");
    n = append_str(line, (DWORD)sizeof(line), n, key);
    n = append_str(line, (DWORD)sizeof(line), n, "=");
    n = append_u32(line, (DWORD)sizeof(line), n, code);
    n = append_str(line, (DWORD)sizeof(line), n, "\r\n");

    file = CreateFileA(path, GENERIC_WRITE, 0u, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return 0;
    }
    ok = (WriteFile(file, line, n, &written, NULL) &&
          written == n &&
          FlushFileBuffers(file)) ? 1 : 0;
    if (!CloseHandle(file)) {
        ok = 0;
    }
    return ok;
}

/* --- CPUID helpers (EFLAGS.ID guarded on i386; mandatory on AMD64) --- */

#if defined(GXP_SMP_HOST_TEST)
extern int gxp_test_has_cpuid(void);
extern void gxp_test_cpuid(DWORD leaf, DWORD *out_eax, DWORD *out_ebx,
                           DWORD *out_ecx, DWORD *out_edx);
#define cpu_has_cpuid gxp_test_has_cpuid
#define cpu_cpuid gxp_test_cpuid
#elif defined(__x86_64__)
static int cpu_has_cpuid(void) {
    /* CPUID is architecturally mandatory on all AMD64 processors. */
    return 1;
}

static void cpu_cpuid(DWORD leaf, DWORD *out_eax, DWORD *out_ebx,
                      DWORD *out_ecx, DWORD *out_edx) {
    DWORD a = leaf;
    DWORD b = 0u;
    DWORD c = 0u;
    DWORD d = 0u;
    __asm__ __volatile__ (
        "cpuid"
        : "+a"(a), "=b"(b), "+c"(c), "=d"(d)
        :
        : "memory"
    );
    if (out_eax) *out_eax = a;
    if (out_ebx) *out_ebx = b;
    if (out_ecx) *out_ecx = c;
    if (out_edx) *out_edx = d;
}
#elif defined(__i386__)
static int cpu_has_cpuid(void) {
    DWORD before = 0u;
    DWORD after = 0u;
    __asm__ __volatile__ (
        "pushfl\n\t"
        "popl %0\n\t"
        "movl %0, %1\n\t"
        "xorl $0x00200000, %1\n\t"
        "pushl %1\n\t"
        "popfl\n\t"
        "pushfl\n\t"
        "popl %1\n\t"
        "pushl %0\n\t"
        "popfl\n\t"
        : "=&r"(before), "=&r"(after)
        :
        : "cc"
    );
    return ((before ^ after) & 0x00200000u) != 0u;
}

static void cpu_cpuid(DWORD leaf, DWORD *out_eax, DWORD *out_ebx,
                      DWORD *out_ecx, DWORD *out_edx) {
    DWORD a = leaf;
    DWORD b = 0u;
    DWORD c = 0u;
    DWORD d = 0u;
    __asm__ __volatile__ (
        "cpuid"
        : "+a"(a), "=b"(b), "+c"(c), "=d"(d)
        :
        : "memory"
    );
    if (out_eax) *out_eax = a;
    if (out_ebx) *out_ebx = b;
    if (out_ecx) *out_ecx = c;
    if (out_edx) *out_edx = d;
}
#else
#error "GXPSMP requires an i386 or x86_64 target"
#endif

static int read_apic_id(DWORD *out_apic_id) {
    DWORD max_leaf = 0u;
    DWORD ebx1 = 0u;

    *out_apic_id = 0u;
    if (!cpu_has_cpuid()) {
        return 0;
    }
    cpu_cpuid(0u, &max_leaf, NULL, NULL, NULL);
    if (max_leaf < 1u) {
        return 0;
    }
    cpu_cpuid(1u, NULL, &ebx1, NULL, NULL);
    *out_apic_id = (ebx1 >> 24) & 0xFFu;
    return 1;
}

/* --- Atomic unique bit claim (32-bit on i386, 64-bit on AMD64) --- */

static int atomic_claim_unique_bit(volatile smp_mask_t *mask_ptr, smp_mask_t bit_mask) {
    for (;;) {
        smp_mask_t cur = *mask_ptr;
        smp_mask_t next;
        if ((cur & bit_mask) != (smp_mask_t)0u) {
            return 0;
        }
        next = cur | bit_mask;
        if (atomic_cas_mask(mask_ptr, next, cur) == cur) {
            return 1;
        }
    }
}

/* --- Deterministic per-CPU integer workload (zero libc / zero FP) --- */

static DWORD mix_step(DWORD state, DWORD cpu_idx, DWORD round) {
    DWORD x = state ^ ((cpu_idx * 0x9E3779B1u) + (round * 0x85EBCA6Bu) + 0x243F6A88u);
    x ^= (x << 13);
    x ^= (x >> 17);
    x ^= (x << 5);
    x = (x * 0x45D9F3Bu) + (round ^ 0xA5A55A5Au);
    return x;
}

static DWORD compute_expected_digest(DWORD cpu_idx) {
    DWORD acc = 0x13579BDFu ^ ((cpu_idx + 1u) * 0x27D4EB2Du);
    DWORD scratch[SMP_STACK_WORDS];
    DWORD k, r;

    for (k = 0u; k < SMP_STACK_WORDS; k++) {
        acc = mix_step(acc, cpu_idx, k);
        scratch[k] = acc ^ (0x517CC1B7u + (k * 0x1021u));
    }
    for (r = 0u; r < SMP_PHASE_ROUNDS; r++) {
        acc = mix_step(acc, cpu_idx, 0x100u + r);
    }
    for (k = 0u; k < SMP_STACK_WORDS; k++) {
        acc = mix_step(acc ^ scratch[k], cpu_idx, 0x200u + k);
    }
    for (r = 0u; r < SMP_PHASE_ROUNDS; r++) {
        acc = mix_step(acc, cpu_idx, 0x300u + r);
    }
    return acc;
}

/* --- Native per-processor worker thread --- */

static DWORD WINAPI worker_proc(LPVOID param) {
    WorkerSlot *w = (WorkerSlot *)param;
    DWORD cpu_idx = w->index;
    smp_mask_t my_mask = w->expected_mask;
    DWORD acc = 0x13579BDFu ^ ((cpu_idx + 1u) * 0x27D4EB2Du);
    DWORD scratch[SMP_STACK_WORDS];
    DWORD expected_scratch[SMP_STACK_WORDS];
    DWORD apic1 = 0u, apic2 = 0u, apic3 = 0u;
    DWORD k, r;
    LONG seq;

    if (WaitForSingleObject(g_start_event, SMP_WORKER_TIMEOUT_MS) != WAIT_OBJECT_0 ||
        g_abort_flag != 0) {
        atomic_xchg32(&w->status, WST_ABORTED);
        return WST_ABORTED;
    }

    /* Confirm our exact single-CPU affinity stuck before inspecting CPUID. */
    if (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)my_mask) != (DWORD_PTR)my_mask) {
        atomic_xchg32(&w->status, WST_AFFINITY_DRIFT);
        return WST_AFFINITY_DRIFT;
    }
    w->observed_tid = GetCurrentThreadId();

    /* Sample Initial APIC ID from CPUID leaf 1. Required for target 2..SMP_MAX_CPUS. */
    if (read_apic_id(&apic1)) {
        w->cpuid_ok = 1u;
        w->apic_id = apic1;
    } else {
        w->cpuid_ok = 0u;
        if (g_target >= 2u) {
            atomic_xchg32(&w->status, WST_NO_CPUID);
            return WST_NO_CPUID;
        }
    }

    /* Atomic arrival sequence and unique start bitmask claim. */
    seq = atomic_inc32(&g_arrival_count);
    if (seq < 1 || (DWORD)seq > g_target) {
        atomic_xchg32(&w->status, WST_BAD_SEQ);
        return WST_BAD_SEQ;
    }
    w->arrival_seq = (DWORD)seq;

    if (!atomic_claim_unique_bit(&g_unique_mask, my_mask)) {
        atomic_xchg32(&w->status, WST_DUP_MASK);
        return WST_DUP_MASK;
    }
    w->mask_claimed = 1u;

    /* Phase 1: stack population, deterministic work, and shared atomic increments. */
    for (k = 0u; k < SMP_STACK_WORDS; k++) {
        DWORD v;
        acc = mix_step(acc, cpu_idx, k);
        v = acc ^ (0x517CC1B7u + (k * 0x1021u));
        scratch[k] = v;
        expected_scratch[k] = v;
    }
    for (r = 0u; r < SMP_PHASE_ROUNDS; r++) {
        acc = mix_step(acc, cpu_idx, 0x100u + r);
    }
    for (r = 0u; r < SMP_PHASE_INTERLOCKED; r++) {
        atomic_inc32(&g_shared_counter);
    }

    /* Voluntary yield permits time-sliced / preemptive scheduling with zero spin-wait. */
    Sleep(1u);
    if (g_abort_flag != 0) {
        atomic_xchg32(&w->status, WST_ABORTED);
        return WST_ABORTED;
    }

    /* Post-yield pin and CPUID APIC ID stability check. */
    if (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)my_mask) != (DWORD_PTR)my_mask) {
        atomic_xchg32(&w->status, WST_AFFINITY_DRIFT);
        return WST_AFFINITY_DRIFT;
    }
    if (w->cpuid_ok) {
        if (!read_apic_id(&apic2) || apic2 != apic1) {
            atomic_xchg32(&w->status, WST_APIC_DRIFT);
            return WST_APIC_DRIFT;
        }
    }

    /* Verify stack buffer survived preemption intact and run Phase 2. */
    for (k = 0u; k < SMP_STACK_WORDS; k++) {
        if (scratch[k] != expected_scratch[k]) {
            atomic_xchg32(&w->status, WST_BAD_DIGEST);
            return WST_BAD_DIGEST;
        }
        acc = mix_step(acc ^ scratch[k], cpu_idx, 0x200u + k);
    }
    for (r = 0u; r < SMP_PHASE_ROUNDS; r++) {
        acc = mix_step(acc, cpu_idx, 0x300u + r);
    }
    for (r = 0u; r < SMP_PHASE_INTERLOCKED; r++) {
        atomic_inc32(&g_shared_counter);
    }

    /* Second yield (quantum handoff) and final pin + APIC ID stability check. */
    Sleep(0u);
    if (g_abort_flag != 0) {
        atomic_xchg32(&w->status, WST_ABORTED);
        return WST_ABORTED;
    }
    if (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)my_mask) != (DWORD_PTR)my_mask) {
        atomic_xchg32(&w->status, WST_AFFINITY_DRIFT);
        return WST_AFFINITY_DRIFT;
    }
    if (w->cpuid_ok) {
        if (!read_apic_id(&apic3) || apic3 != apic1) {
            atomic_xchg32(&w->status, WST_APIC_DRIFT);
            return WST_APIC_DRIFT;
        }
    }

    w->digest = acc;
    if (acc != w->expected_digest) {
        atomic_xchg32(&w->status, WST_BAD_DIGEST);
        return WST_BAD_DIGEST;
    }
    if (!atomic_claim_unique_bit(&g_done_mask, my_mask)) {
        atomic_xchg32(&w->status, WST_DUP_MASK);
        return WST_DUP_MASK;
    }
    w->done_claimed = 1u;

    atomic_inc32(&g_completed_count);
    atomic_xchg32(&w->status, WST_OK);
    return WST_OK;
}

static int map_worker_status_to_rc(DWORD wst) {
    switch (wst) {
    case WST_AFFINITY_DRIFT: return RC_WORKER_AFFINITY_DRIFT;
    case WST_NO_CPUID:       return RC_NO_CPUID;
    case WST_APIC_DRIFT:     return RC_APIC_DRIFT;
    case WST_BAD_SEQ:        return RC_INTERLOCKED_COUNT;
    case WST_DUP_MASK:       return RC_INTERLOCKED_MASK;
    case WST_BAD_DIGEST:     return RC_WORKER_BAD_DIGEST;
    default:                 return RC_WORKER_EXIT;
    }
}

static void record_apic_bit(DWORD apic_seen[8], DWORD apic_id) {
    if (apic_id < 256u) {
        apic_seen[apic_id >> 5] |= (1u << (apic_id & 31u));
    }
}

static DWORD count_unique_apics(const DWORD apic_seen[8]) {
    DWORD total = 0u;
    DWORD i;
    for (i = 0u; i < 8u; i++) {
        total += popcount32(apic_seen[i]);
    }
    return total;
}

static int verify_single_worker(DWORD i, DWORD exit_code, int *out_err_rc) {
    const WorkerSlot *w = &g_workers[i];
    if (exit_code != WST_OK) {
        *out_err_rc = map_worker_status_to_rc(exit_code);
        return 0;
    }
    if (w->status != WST_OK) {
        *out_err_rc = map_worker_status_to_rc((DWORD)w->status);
        return 0;
    }
    if (w->index != i || w->expected_mask != cpu_bit_mask(i) ||
        w->digest != w->expected_digest) {
        *out_err_rc = RC_WORKER_BAD_DIGEST;
        return 0;
    }
    if (w->observed_tid == 0u || w->observed_tid != g_thread_ids[i]) {
        *out_err_rc = RC_WORKER_DUP_TID;
        return 0;
    }
    if (w->mask_claimed != 1u || w->done_claimed != 1u) {
        *out_err_rc = RC_INTERLOCKED_MASK;
        return 0;
    }
    if (w->arrival_seq < 1u || w->arrival_seq > g_target) {
        *out_err_rc = RC_INTERLOCKED_COUNT;
        return 0;
    }
    return 1;
}

/* --- Freestanding entry point --- */

void entry(void) {
    UINT prev_err_mode;
#if GXP_SMP_ARCH64
    OSVERSIONINFOEXA osvi;
#else
    OSVERSIONINFOA osvi;
#endif
    SYSTEM_INFO si;
    DWORD_PTR proc_mask = (DWORD_PTR)0u;
    DWORD_PTR sys_mask = (DWORD_PTR)0u;
    smp_mask_t expected_mask = (smp_mask_t)0u;
    DWORD start_tick;
    DWORD elapsed_ms = 0u;
    DWORD actual_count = 0u;
    DWORD smpcount = 0u;
    DWORD smpwork = 0u;
    DWORD smpids = 0u;
    DWORD apic_seen[8];
    DWORD created_count = 0u;
    DWORD resumed_count = 0u;
    DWORD i, j;
    int rc = RC_OK;
    int cleanup_ok = 1;
    int sta_eligible = 0;

    (void)g_data_anchor;
    prev_err_mode = SetErrorMode(SEM_FAILCRITICALERRORS |
                                 SEM_NOGPFAULTERRORBOX |
                                 SEM_NOOPENFILEERRORBOX);
    start_tick = GetTickCount();

    zero_bytes(g_workers, (DWORD)sizeof(g_workers));
    zero_bytes(g_threads, (DWORD)sizeof(g_threads));
    zero_bytes(g_thread_ids, (DWORD)sizeof(g_thread_ids));
    zero_bytes(apic_seen, (DWORD)sizeof(apic_seen));
    g_start_event = NULL;
    g_target = 0u;
    g_abort_flag = 0;
    g_arrival_count = 0;
    g_completed_count = 0;
    g_shared_counter = 0;
    g_unique_mask = (smp_mask_t)0u;
    g_done_mask = (smp_mask_t)0u;

#if GXP_SMP_ARCH64
    /* 1. Verify Windows XP Professional x64 Edition SP2 (NT 5.2 Workstation) and strict CLI count. */
    zero_bytes(&osvi, (DWORD)sizeof(osvi));
    osvi.dwOSVersionInfoSize = (DWORD)sizeof(osvi);
    if (!GetVersionExA((OSVERSIONINFOA *)&osvi) ||
        osvi.dwPlatformId != VER_PLATFORM_WIN32_NT ||
        osvi.dwMajorVersion != 5u ||
        osvi.dwMinorVersion != 2u ||
        osvi.wProductType != VER_NT_WORKSTATION ||
        osvi.wServicePackMajor < 2u) {
        rc = RC_BAD_OS;
        goto cleanup;
    }
#else
    /* 1. Verify Windows 2000 (NT 5.0) or Windows XP (NT 5.1) and strict CLI count. */
    zero_bytes(&osvi, (DWORD)sizeof(osvi));
    osvi.dwOSVersionInfoSize = (DWORD)sizeof(osvi);
    if (!GetVersionExA(&osvi) ||
        osvi.dwPlatformId != VER_PLATFORM_WIN32_NT ||
        osvi.dwMajorVersion != 5u ||
        (osvi.dwMinorVersion != 0u && osvi.dwMinorVersion != 1u)) {
        rc = RC_BAD_OS;
        goto cleanup;
    }
#endif
    if (!parse_target_arg(&g_target)) {
        rc = RC_BAD_ARGS;
        goto cleanup;
    }

    /* 2. Require C:\GXP directory and absence of all four smp*.STA files. */
    if (!dir_exists(STA_DIR_PATH)) {
        rc = RC_NO_STA_DIR;
        goto cleanup;
    }
    if (!all_sta_absent()) {
        rc = RC_STA_EXISTS;
        goto cleanup;
    }
    sta_eligible = 1;

    /* 3. Verify native architecture, GetSystemInfo count, and full process affinity. */
    zero_bytes(&si, (DWORD)sizeof(si));
    GetSystemInfo(&si);
    actual_count = si.dwNumberOfProcessors;
    smpcount = (actual_count > SMP_MAX_STA_CODE) ? SMP_MAX_STA_CODE : actual_count;
    if (si.wProcessorArchitecture != SMP_EXPECTED_ARCH) {
        rc = RC_BAD_ARCH;
        goto cleanup;
    }
    if (actual_count != g_target) {
        rc = RC_CPU_COUNT_MISMATCH;
        goto cleanup;
    }

    expected_mask = expected_mask_for_count(g_target);
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &sys_mask)) {
        rc = RC_AFFINITY_QUERY;
        goto cleanup;
    }
    if ((smp_mask_t)sys_mask == (smp_mask_t)0u ||
        popcount_mask((smp_mask_t)sys_mask) != g_target ||
        (smp_mask_t)sys_mask != expected_mask) {
        rc = RC_SYS_AFFINITY_MISMATCH;
        goto cleanup;
    }
    if (proc_mask != sys_mask) {
        rc = RC_PROC_AFFINITY_RESTRICTED;
        goto cleanup;
    }

    /* 4. Create start event and target suspended threads, pinned per processor. */
    g_start_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (g_start_event == NULL) {
        rc = RC_EVENT_CREATE;
        goto cleanup;
    }

    for (i = 0u; i < g_target; i++) {
        smp_mask_t bit_mask = cpu_bit_mask(i);
        g_workers[i].index = i;
        g_workers[i].expected_mask = bit_mask;
        g_workers[i].expected_digest = compute_expected_digest(i);
        g_workers[i].status = WST_PENDING;

        g_threads[i] = CreateThread(NULL, SMP_WORKER_STACK_BYTES, worker_proc,
                                    &g_workers[i], CREATE_SUSPENDED,
                                    &g_thread_ids[i]);
        if (g_threads[i] == NULL) {
            rc = RC_THREAD_CREATE;
            goto cleanup;
        }
        created_count++;

        if (SetThreadAffinityMask(g_threads[i], (DWORD_PTR)bit_mask) == (DWORD_PTR)0u) {
            rc = RC_THREAD_AFFINITY;
            goto cleanup;
        }
    }

    for (i = 0u; i < created_count; i++) {
        DWORD prev_suspend = ResumeThread(g_threads[i]);
        if (prev_suspend != 1u) {
            rc = RC_THREAD_RESUME;
            goto cleanup;
        }
        resumed_count++;
    }

    if (!SetEvent(g_start_event)) {
        rc = RC_EVENT_SIGNAL;
        goto cleanup;
    }

    /* 5. Wait bounded time for all pinned workers (zero busy-spinning). */
    {
        DWORD wait_rc = WaitForMultipleObjects(g_target, g_threads, TRUE,
                                               SMP_WORKER_TIMEOUT_MS);
        if (wait_rc == WAIT_TIMEOUT) {
            atomic_xchg32(&g_abort_flag, 1);
            rc = RC_WAIT_TIMEOUT;
            /* Collect verified stats strictly from workers that already exited. */
            for (i = 0u; i < created_count; i++) {
                if (WaitForSingleObject(g_threads[i], 0u) == WAIT_OBJECT_0) {
                    DWORD exit_code = WST_PENDING;
                    int dummy_rc = RC_WORKER_EXIT;
                    if (GetExitCodeThread(g_threads[i], &exit_code) &&
                        verify_single_worker(i, exit_code, &dummy_rc)) {
                        smpwork++;
                        if (g_workers[i].cpuid_ok) {
                            record_apic_bit(apic_seen, g_workers[i].apic_id);
                        }
                    }
                } else {
                    TerminateThread(g_threads[i], WST_TIMEOUT);
                    WaitForSingleObject(g_threads[i], SMP_TERM_WAIT_MS);
                }
            }
            smpids = count_unique_apics(apic_seen);
            goto cleanup;
        }
        if ((DWORD)(wait_rc - WAIT_OBJECT_0) >= g_target) {
            atomic_xchg32(&g_abort_flag, 1);
            rc = RC_WAIT_FAIL;
            goto cleanup;
        }
    }

    /* 6. Validate every worker's deterministic results, atomics, and APIC IDs. */
    {
        smp_mask_t arrival_seq_mask = (smp_mask_t)0u;
        int first_worker_err = RC_OK;
        int all_cpuid_ok = 1;

        for (i = 0u; i < g_target; i++) {
            DWORD exit_code = WST_PENDING;
            int w_err = RC_OK;
            if (!GetExitCodeThread(g_threads[i], &exit_code)) {
                if (first_worker_err == RC_OK) {
                    first_worker_err = RC_WORKER_EXIT;
                }
                continue;
            }
            if (!verify_single_worker(i, exit_code, &w_err)) {
                if (first_worker_err == RC_OK) {
                    first_worker_err = w_err;
                }
                continue;
            }
            smpwork++;
            arrival_seq_mask |= cpu_bit_mask(g_workers[i].arrival_seq - 1u);
            if (g_workers[i].cpuid_ok) {
                record_apic_bit(apic_seen, g_workers[i].apic_id);
            } else {
                all_cpuid_ok = 0;
            }
        }
        smpids = count_unique_apics(apic_seen);

        /* Verify all native thread IDs are mutually distinct. */
        if (first_worker_err == RC_OK) {
            for (i = 0u; i < g_target; i++) {
                for (j = i + 1u; j < g_target; j++) {
                    if (g_workers[i].observed_tid == g_workers[j].observed_tid) {
                        first_worker_err = RC_WORKER_DUP_TID;
                        break;
                    }
                }
                if (first_worker_err != RC_OK) {
                    break;
                }
            }
        }

        if (first_worker_err != RC_OK) {
            rc = first_worker_err;
            goto cleanup;
        }
        if (smpwork != g_target) {
            rc = RC_WORKER_EXIT;
            goto cleanup;
        }
        if (g_arrival_count != (LONG)g_target ||
            arrival_seq_mask != expected_mask ||
            g_completed_count != (LONG)g_target ||
            g_shared_counter != (LONG)(g_target * SMP_TOTAL_INTERLOCKED)) {
            rc = RC_INTERLOCKED_COUNT;
            goto cleanup;
        }
        if (g_unique_mask != expected_mask ||
            g_done_mask != expected_mask) {
            rc = RC_INTERLOCKED_MASK;
            goto cleanup;
        }
        if (g_target >= 2u) {
            if (!all_cpuid_ok) {
                rc = RC_NO_CPUID;
                goto cleanup;
            }
            if (smpids != g_target) {
                rc = RC_APIC_NOT_UNIQUE;
                goto cleanup;
            }
        }
    }

cleanup:
    /* 7. Deterministic teardown of any created threads and synchronization handles. */
    if (created_count > 0u) {
        if (rc != RC_OK && rc != RC_WAIT_TIMEOUT) {
            atomic_xchg32(&g_abort_flag, 1);
            if (g_start_event != NULL) {
                SetEvent(g_start_event);
            }
            for (i = resumed_count; i < created_count; i++) {
                if (g_threads[i] != NULL) {
                    ResumeThread(g_threads[i]);
                }
            }
            WaitForMultipleObjects(created_count, g_threads, TRUE, SMP_ABORT_WAIT_MS);
            for (i = 0u; i < created_count; i++) {
                if (g_threads[i] != NULL &&
                    WaitForSingleObject(g_threads[i], 0u) != WAIT_OBJECT_0) {
                    TerminateThread(g_threads[i], WST_ABORTED);
                    WaitForSingleObject(g_threads[i], SMP_TERM_WAIT_MS);
                }
            }
        }
        for (i = 0u; i < created_count; i++) {
            if (g_threads[i] != NULL) {
                if (!CloseHandle(g_threads[i])) {
                    cleanup_ok = 0;
                }
                g_threads[i] = NULL;
            }
        }
    }
    if (g_start_event != NULL) {
        if (!CloseHandle(g_start_event)) {
            cleanup_ok = 0;
        }
        g_start_event = NULL;
    }
    SetErrorMode(prev_err_mode);

    if (rc == RC_OK && !cleanup_ok) {
        rc = RC_CLEANUP_FAIL;
    }

    /* 8. Flush strict numeric C:\GXP\NAME.STA evidence (smp written last). */
    if (rc != RC_NO_STA_DIR && rc != RC_STA_EXISTS) {
        int can_write = sta_eligible;
        if (!can_write) {
            can_write = dir_exists(STA_DIR_PATH) && all_sta_absent();
        }
        if (can_write) {
            int ok_count = write_sta_code(STA_COUNT_PATH, "smpcount", smpcount);
            int ok_work = write_sta_code(STA_WORK_PATH, "smpwork", smpwork);
            int ok_ids = write_sta_code(STA_IDS_PATH, "smpids", smpids);
            if (rc == RC_OK && (!ok_count || !ok_work || !ok_ids)) {
                rc = RC_STA_WRITE;
            }
            if (!write_sta_code(STA_MAIN_PATH, "smp", (DWORD)rc) && rc == RC_OK) {
                rc = RC_STA_WRITE;
            }
        } else if (rc == RC_OK) {
            rc = RC_STA_WRITE;
        }
    }

    elapsed_ms = (DWORD)(GetTickCount() - start_tick);

    /* 9. Emit plain allowlisted numeric-only stdout and exit deterministically. */
    out_kv_u32("RC", (DWORD)rc);
    out_kv_u32("PASS", (rc == RC_OK) ? 1u : 0u);
    out_kv_u32("TARGET", g_target);
    out_kv_u32("SMPCOUNT", smpcount);
    out_kv_u32("SMPWORK", smpwork);
    out_kv_u32("SMPIDS", smpids);
    out_kv_u32("INTERLOCKED", (g_shared_counter > 0) ? (DWORD)g_shared_counter : 0u);
    out_kv_u32("ELAPSED_MS", elapsed_ms);

    ExitProcess((UINT)rc);
}
