// SPDX-License-Identifier: MIT
/*
 * Freestanding native AMD64 NT 5.2 CPU strong-scaling benchmark and opt-in
 * sustained CPU exercise (GXPCORE.EXE) for disposable offline Windows XP
 * Professional x64 Edition SP2 lab guests.
 *
 * - Zero CRT, zero libgcc, zero SSE/FPU, zero Ring-3 port I/O, zero network,
 *   zero spin-wait, zero critical sections, zero raw host/guest identifiers.
 * - CLI modes:
 *     GXPCORE.EXE <N>           Single-run scaling test (1 round = 192 tasks =
 *                               19,200 SHA-256 blocks), emitting WORKSTRT.STA,
 *                               WORKEND.STA, WORKRC.STA (workstart/end/rc).
 *     GXPCORE.EXE <N> /sustain  Sustained CPU exercise (64 fixed rounds of the
 *                               same 192 tasks = 12,288 tasks = 1,228,800
 *                               blocks) with no idle waits between rounds,
 *                               per-round APIC stability checks, aggregate
 *                               validation of every round, and longer bounded
 *                               timeouts, emitting LDSTRT.STA, LDEND.STA,
 *                               LDRC.STA (loadstart/end/rc).
 *   <N> is a single decimal logical CPU / worker count in 1..64 (primary
 *   scaling sweep: 4, 8, 12, 16; fixed 192 tasks divide evenly for 1, 2, 3, 4,
 *   6, 8, 12, 16, 24, 32, 48, 64).
 * - Verifies Windows XP Pro x64 SP2 (NT 5.2 Workstation), native AMD64
 *   architecture, logical CPU availability, and unrestricted native 64-bit
 *   process affinity mask.
 * - Creates N suspended native threads, pins each worker i to (1ULL << i)
 *   before resuming, synchronizes all workers onto their pinned CPUs via a
 *   kernel ready event (verifying pre-work affinity and CPUID leaf 1 Initial
 *   APIC ID outside timing), flushes the mode's start marker immediately
 *   before signaling the manual-reset start event, executes the fixed
 *   strong-scaling chained SHA-256 integer workload across the N workers,
 *   re-verifies affinity and APIC ID stability, flushes the mode's end marker
 *   once all workers join, validates unique APIC IDs, completed task/round
 *   counts, and deterministic 128-bit (XOR + SUM) golden digest of every
 *   round, cleans up handles, and flushes the mode's RC marker last with 0 on
 *   full pass or nonzero <= 99 on failure.
 */

#if !defined(GXP_COREBENCH_WORKLOAD_ONLY)
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0502
#define _WIN32_WINNT 0x0502
#include <windows.h>
#if !defined(__x86_64__) && !defined(_M_AMD64)
#error "GXPCORE requires an AMD64 (x86_64) target"
#endif
typedef ULONG_PTR bench_mask_t;
#else
#include <stddef.h>
#include <stdint.h>
typedef uint32_t DWORD;
typedef uint64_t ULONGLONG;
#endif

/*
 * Strong-scaling workload geometry:
 *  - 192 independent tasks per round (LCM of 4, 8, 12, 16, 32, 64 = 192).
 *    N=4 -> 48 tasks/worker, N=8 -> 24, N=12 -> 16, N=16 -> 12 per round.
 *  - Each task runs a chained FIPS 180-4 SHA-256 compression sequence of
 *    BENCH_BLOCKS_PER_TASK 64-byte blocks initialized from (seed, task_id).
 *  - Every task produces a deterministic 64-bit folded digest; workers fold
 *    their slice with commutative/associative XOR and unsigned 64-bit SUM so
 *    all partitions of tasks 0..191 yield the exact same 128-bit golden pair
 *    for every round.
 *  - Single-run mode executes 1 round (192 tasks, 19,200 blocks).
 *  - Sustained mode (/sustain) executes 64 fixed rounds back-to-back with no
 *    idle waits (12,288 tasks, 1,228,800 blocks) and validates every round.
 */
#define BENCH_MIN_CPUS             1u
#define BENCH_MAX_CPUS             64u
#define BENCH_TOTAL_TASKS          192u
#define BENCH_BLOCKS_PER_TASK      100u
#define BENCH_SEED_INIT            0x47585043u  /* "GXPC" */
#define BENCH_SINGLE_ROUNDS        1u
#define BENCH_SUSTAIN_ROUNDS       64u
#define BENCH_SUSTAIN_TOTAL_TASKS  (BENCH_TOTAL_TASKS * BENCH_SUSTAIN_ROUNDS)

/* Golden 128-bit digest per round (XOR + SUM over tasks 0..191, 100 blocks/task). */
#define BENCH_EXPECTED_XOR         0x2DB92C8A03C3DC87ULL
#define BENCH_EXPECTED_SUM         0x80A6AED1FEAEFB99ULL

/* Per-worker round accumulator table (1024 bytes = 8 * 128B cache lines). */
typedef struct {
    ULONGLONG xor_acc[BENCH_SUSTAIN_ROUNDS];
    ULONGLONG sum_acc[BENCH_SUSTAIN_ROUNDS];
} WorkerRounds;

typedef char gxp_assert_worker_rounds[(sizeof(WorkerRounds) == 1024u) ? 1 : -1];
typedef char gxp_assert_sustain_rounds[(BENCH_SUSTAIN_ROUNDS == 64u) ? 1 : -1];
typedef char gxp_assert_sustain_tasks[(BENCH_SUSTAIN_TOTAL_TASKS == 12288u) ? 1 : -1];

static const DWORD g_sha256_iv[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u
};

static const DWORD g_sha256_k[64] = {
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u,
    0x3956C25Bu, 0x59F111F1u, 0x923F82A4u, 0xAB1C5ED5u,
    0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u,
    0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u,
    0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu,
    0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
    0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u,
    0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u,
    0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u,
    0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u,
    0xA2BFE8A1u, 0xA81A664Bu, 0xC24B8B70u, 0xC76C51A3u,
    0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
    0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u,
    0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
    0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u,
    0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u
};

static inline DWORD rotr32(DWORD x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void sha256_compress(DWORD h[8], DWORD w[64]) {
    DWORD a, b, c, d, e, f, g, hh;
    DWORD i;

    for (i = 16u; i < 64u; i++) {
        DWORD x0 = w[i - 15u];
        DWORD x1 = w[i - 2u];
        DWORD s0 = rotr32(x0, 7u) ^ rotr32(x0, 18u) ^ (x0 >> 3);
        DWORD s1 = rotr32(x1, 17u) ^ rotr32(x1, 19u) ^ (x1 >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    a = h[0];
    b = h[1];
    c = h[2];
    d = h[3];
    e = h[4];
    f = h[5];
    g = h[6];
    hh = h[7];

    for (i = 0u; i < 64u; i++) {
        DWORD S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        DWORD ch = (e & f) ^ ((~e) & g);
        DWORD t1 = hh + S1 + ch + g_sha256_k[i] + w[i];
        DWORD S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        DWORD maj = (a & b) ^ (a & c) ^ (b & c);
        DWORD t2 = S0 + maj;

        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
static ULONGLONG run_task(DWORD seed, DWORD task_id) {
    DWORD h[8];
    DWORD w[64];
    DWORD blk, k;
    DWORD tag = seed ^ ((task_id + 1u) * 0x9E3779B9u);

    for (k = 0u; k < 8u; k++) {
        h[k] = g_sha256_iv[k];
    }

    for (blk = 0u; blk < BENCH_BLOCKS_PER_TASK; blk++) {
        DWORD mix = tag + (blk * 0x85EBCA6Bu);
        for (k = 0u; k < 8u; k++) {
            DWORD hk = h[k];
            w[k] = hk ^ (mix + (k * 0x27D4EB2Du));
            w[k + 8u] = rotr32(hk + mix, (k & 7u) + 3u) ^ (task_id + (k * 0x165667B1u));
        }
        sha256_compress(h, w);
    }

    {
        DWORD lo = h[0] ^ h[2] ^ h[4] ^ h[6];
        DWORD hi = h[1] ^ h[3] ^ h[5] ^ h[7];
        return (((ULONGLONG)hi) << 32) | (ULONGLONG)lo;
    }
}

static int is_hspace(char c) {
    return (c == ' ' || c == '\t');
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int is_sustain_token(const char *p, const char **out_next) {
    static const char k_sustain[] = "/sustain";
    DWORD i;
    for (i = 0u; i < 8u; i++) {
        if (ascii_lower(p[i]) != k_sustain[i]) {
            return 0;
        }
    }
    if (p[8] != '\0' && !is_hspace(p[8])) {
        return 0;
    }
    if (out_next) {
        *out_next = p + 8;
    }
    return 1;
}

/*
 * Strict CLI parser:
 *   GXPCORE.EXE <N>
 *   GXPCORE.EXE <N> /sustain
 * Accepts decimal N in 1..64 without leading zero, optional ASCII
 * case-insensitive /sustain token, and optional trailing horizontal
 * whitespace (e.g. from cmd.exe output redirection). Sets *out_sustain = 1
 * when an explicit /sustain token is present so pre-flight failures select
 * LDRC.STA instead of colliding with WORK*.STA.
 */
static int parse_cli_cmdline(const char *p, DWORD *out_target, int *out_sustain) {
    DWORD val = 0u;
    DWORD digits = 0u;
    int n_valid = 1;
    int sustain = 0;

    *out_target = 0u;
    *out_sustain = 0;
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

    if (is_sustain_token(p, &p)) {
        *out_sustain = 1;
        return 0;
    }

    if (*p < '1' || *p > '9') {
        n_valid = 0;
    } else {
        while (*p >= '0' && *p <= '9') {
            if (digits >= 2u) {
                n_valid = 0;
                break;
            }
            val = (val * 10u) + (DWORD)(*p - '0');
            digits++;
            p++;
        }
        if (*p != '\0' && !is_hspace(*p)) {
            n_valid = 0;
        }
        if (val < BENCH_MIN_CPUS || val > BENCH_MAX_CPUS) {
            n_valid = 0;
        }
    }
    if (!n_valid) {
        while (*p && !is_hspace(*p)) {
            p++;
        }
    }

    while (is_hspace(*p)) {
        p++;
    }
    if (*p != '\0') {
        const char *after_opt = p;
        if (!is_sustain_token(p, &after_opt)) {
            return 0;
        }
        sustain = 1;
        p = after_opt;
        while (is_hspace(*p)) {
            p++;
        }
        if (*p != '\0') {
            *out_sustain = sustain;
            return 0;
        }
    }

    *out_sustain = sustain;
    if (!n_valid) {
        return 0;
    }
    *out_target = val;
    return 1;
}

/*
 * Aggregate partial worker digests for every round r in 0..rounds-1 and
 * verify that each round independently matches the golden (XOR, SUM) pair
 * and that the aggregate sum across all rounds matches rounds * EXPECTED_SUM.
 */
static int bench_validate_rounds(const WorkerRounds *worker_rounds,
                                 DWORD worker_count,
                                 DWORD rounds,
                                 ULONGLONG *out_last_xor,
                                 ULONGLONG *out_last_sum,
                                 ULONGLONG *out_total_sum,
                                 DWORD *out_rounds_ok) {
    ULONGLONG total_sum = 0ULL;
    ULONGLONG last_xor = 0ULL;
    ULONGLONG last_sum = 0ULL;
    DWORD rounds_ok = 0u;
    DWORD r, i;

    *out_last_xor = 0ULL;
    *out_last_sum = 0ULL;
    *out_total_sum = 0ULL;
    *out_rounds_ok = 0u;

    if (worker_count < BENCH_MIN_CPUS || worker_count > BENCH_MAX_CPUS ||
        rounds == 0u || rounds > BENCH_SUSTAIN_ROUNDS) {
        return 0;
    }

    for (r = 0u; r < rounds; r++) {
        ULONGLONG rx = 0ULL;
        ULONGLONG rs = 0ULL;
        for (i = 0u; i < worker_count; i++) {
            rx ^= worker_rounds[i].xor_acc[r];
            rs += worker_rounds[i].sum_acc[r];
        }
        last_xor = rx;
        last_sum = rs;
        total_sum += rs;
        if (rx != BENCH_EXPECTED_XOR || rs != BENCH_EXPECTED_SUM) {
            *out_last_xor = last_xor;
            *out_last_sum = last_sum;
            *out_total_sum = total_sum;
            *out_rounds_ok = rounds_ok;
            return 0;
        }
        rounds_ok++;
    }

    *out_last_xor = last_xor;
    *out_last_sum = last_sum;
    *out_total_sum = total_sum;
    *out_rounds_ok = rounds_ok;
    if (rounds_ok != rounds ||
        total_sum != (((ULONGLONG)rounds) * BENCH_EXPECTED_SUM)) {
        return 0;
    }
    return 1;
}

#if !defined(GXP_COREBENCH_WORKLOAD_ONLY)

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFFu)
#endif
#ifndef ERROR_FILE_NOT_FOUND
#define ERROR_FILE_NOT_FOUND 2u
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

#define BENCH_WORKER_STACK_BYTES        65536u
#define BENCH_READY_TIMEOUT_MS          30000u
#define BENCH_WORKER_TIMEOUT_MS         120000u
#define BENCH_SUSTAIN_READY_TIMEOUT_MS  60000u
#define BENCH_SUSTAIN_WORKER_TIMEOUT_MS 1200000u
#define BENCH_ABORT_WAIT_MS             3000u
#define BENCH_TERM_WAIT_MS              250u
#define BENCH_MAX_STA_CODE              99u

#define STA_DIR_PATH                    "C:\\GXP"
#define STA_WORK_START_PATH             "C:\\GXP\\WORKSTRT.STA"
#define STA_WORK_END_PATH               "C:\\GXP\\WORKEND.STA"
#define STA_WORK_RC_PATH                "C:\\GXP\\WORKRC.STA"
#define STA_LOAD_START_PATH             "C:\\GXP\\LDSTRT.STA"
#define STA_LOAD_END_PATH               "C:\\GXP\\LDEND.STA"
#define STA_LOAD_RC_PATH                "C:\\GXP\\LDRC.STA"

typedef struct {
    const char *start_path;
    const char *end_path;
    const char *rc_path;
    const char *start_key;
    const char *end_key;
    const char *rc_key;
    DWORD       rounds;
    DWORD       ready_timeout_ms;
    DWORD       worker_timeout_ms;
} BenchModeConfig;

static const BenchModeConfig g_mode_single = {
    STA_WORK_START_PATH,
    STA_WORK_END_PATH,
    STA_WORK_RC_PATH,
    "workstart",
    "workend",
    "workrc",
    BENCH_SINGLE_ROUNDS,
    BENCH_READY_TIMEOUT_MS,
    BENCH_WORKER_TIMEOUT_MS
};

static const BenchModeConfig g_mode_sustain = {
    STA_LOAD_START_PATH,
    STA_LOAD_END_PATH,
    STA_LOAD_RC_PATH,
    "loadstart",
    "loadend",
    "loadrc",
    BENCH_SUSTAIN_ROUNDS,
    BENCH_SUSTAIN_READY_TIMEOUT_MS,
    BENCH_SUSTAIN_WORKER_TIMEOUT_MS
};

/* --- Baseline AMD64 inline LOCK atomics (XP x64 KERNEL32 omits Interlocked*) --- */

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

static bench_mask_t atomic_cas_mask(volatile bench_mask_t *p,
                                    bench_mask_t exchange,
                                    bench_mask_t comparand) {
    bench_mask_t prev = comparand;
    __asm__ __volatile__ (
        "lock; cmpxchgq %2, %1"
        : "+a"(prev), "+m"(*p)
        : "r"(exchange)
        : "memory", "cc"
    );
    return prev;
}

/* Deterministic exit codes: 0 on full pass, 10..64 on failure (all <= 99). */
enum {
    RC_OK                        = 0,

    /* 10..13: OS, arguments, and C:\GXP status pre-flight */
    RC_BAD_OS                    = 10,
    RC_BAD_ARGS                  = 11,
    RC_NO_STA_DIR                = 12,
    RC_STA_EXISTS                = 13,

    /* 20..24: System architecture, processor availability, and process affinity */
    RC_BAD_ARCH                  = 20,
    RC_CPU_COUNT_MISMATCH        = 21,
    RC_AFFINITY_QUERY            = 22,
    RC_SYS_AFFINITY_MISMATCH     = 23,
    RC_PROC_AFFINITY_RESTRICTED  = 24,

    /* 30..37: Worker creation, pinning, synchronized event launch, and join */
    RC_EVENT_CREATE              = 30,
    RC_THREAD_CREATE             = 31,
    RC_THREAD_AFFINITY           = 32,
    RC_THREAD_RESUME             = 33,
    RC_EVENT_SIGNAL              = 34,
    RC_WAIT_TIMEOUT              = 35,
    RC_WAIT_FAIL                 = 36,
    RC_READY_TIMEOUT             = 37,

    /* 40..46: Worker completion, affinity, deterministic digest, and atomics */
    RC_WORKER_EXIT               = 40,
    RC_WORKER_AFFINITY_DRIFT     = 41,
    RC_WORKER_BAD_DIGEST         = 42,
    RC_WORKER_DUP_TID            = 43,
    RC_INTERLOCKED_COUNT         = 44,
    RC_INTERLOCKED_MASK          = 45,
    RC_TASK_COUNT                = 46,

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
    WST_DUP_MASK        = 7
};

/* 128-byte padded per-worker slot avoids false sharing on x86 (64B) & Apple Silicon (128B). */
typedef struct {
    bench_mask_t   expected_mask;
    ULONGLONG      xor_acc;
    ULONGLONG      sum_acc;
    DWORD          index;
    DWORD          task_start;
    DWORD          task_end;
    DWORD          tasks_done;
    volatile DWORD seed;
    DWORD          rounds_target;
    DWORD          rounds_done;
    DWORD          observed_tid;
    DWORD          apic_id;
    DWORD          cpuid_ok;
    DWORD          ready_claimed;
    DWORD          done_claimed;
    volatile LONG  status;
    DWORD          pad[13];
} WorkerSlot;

typedef char gxp_assert_mask_width[(sizeof(bench_mask_t) == sizeof(DWORD_PTR)) ? 1 : -1];
typedef char gxp_assert_mask_bits[(sizeof(bench_mask_t) * 8u == BENCH_MAX_CPUS) ? 1 : -1];
typedef char gxp_assert_wait_limit[(BENCH_MAX_CPUS <= MAXIMUM_WAIT_OBJECTS) ? 1 : -1];
typedef char gxp_assert_worker_slot[(sizeof(WorkerSlot) == 128u) ? 1 : -1];
typedef char gxp_assert_div4[(BENCH_TOTAL_TASKS % 4u == 0u) ? 1 : -1];
typedef char gxp_assert_div8[(BENCH_TOTAL_TASKS % 8u == 0u) ? 1 : -1];
typedef char gxp_assert_div12[(BENCH_TOTAL_TASKS % 12u == 0u) ? 1 : -1];
typedef char gxp_assert_div16[(BENCH_TOTAL_TASKS % 16u == 0u) ? 1 : -1];

/* Volatile runtime seed in .data prevents compile-time constant folding of workload. */
static volatile DWORD g_bench_seed = BENCH_SEED_INIT;

#if defined(__GNUC__)
static WorkerSlot   g_workers[BENCH_MAX_CPUS] __attribute__((aligned(128)));
static WorkerRounds g_worker_rounds[BENCH_MAX_CPUS] __attribute__((aligned(128)));
#else
static WorkerSlot   g_workers[BENCH_MAX_CPUS];
static WorkerRounds g_worker_rounds[BENCH_MAX_CPUS];
#endif
static HANDLE g_threads[BENCH_MAX_CPUS];
static DWORD  g_thread_ids[BENCH_MAX_CPUS];
static HANDLE g_ready_event;
static HANDLE g_start_event;
static DWORD  g_target;
static DWORD  g_worker_timeout_ms;

static volatile LONG g_abort_flag;
static volatile LONG g_ready_count;
static volatile LONG g_completed_count;
static volatile bench_mask_t g_ready_mask;
static volatile bench_mask_t g_done_mask;

/* --- Freestanding memory, bit, and formatting helpers (no CRT / libgcc) --- */

static void zero_bytes(void *dst, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)dst;
    while (len--) {
        *p++ = 0u;
    }
}

static bench_mask_t cpu_bit_mask(DWORD cpu_idx) {
    return ((bench_mask_t)1u) << cpu_idx;
}

static bench_mask_t expected_mask_for_count(DWORD count) {
    if (count == 0u) {
        return (bench_mask_t)0u;
    }
    if (count >= BENCH_MAX_CPUS) {
        return ~(bench_mask_t)0u;
    }
    return (((bench_mask_t)1u) << count) - (bench_mask_t)1u;
}

static DWORD popcount32(DWORD v) {
    DWORD n = 0u;
    while (v != 0u) {
        v &= (v - 1u);
        n++;
    }
    return n;
}

static DWORD popcount_mask(bench_mask_t v) {
    DWORD n = 0u;
    while (v != (bench_mask_t)0u) {
        v &= (v - (bench_mask_t)1u);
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

/* --- C:\GXP\*.STA write-through helpers (exact GXPN5V1 protocol) --- */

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

static int all_sta_absent(const BenchModeConfig *mode) {
    return path_is_absent(mode->start_path) &&
           path_is_absent(mode->end_path) &&
           path_is_absent(mode->rc_path);
}

static int write_sta_code(const char *path, const char *key, DWORD code) {
    char line[64];
    DWORD n = 0u;
    DWORD written = 0u;
    HANDLE file;
    int ok;

    if (code > BENCH_MAX_STA_CODE) {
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

/* --- CPUID leaf 0/1 Initial APIC ID (EBX[31:24]) --- */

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

static int read_apic_id(DWORD *out_apic_id) {
    DWORD max_leaf = 0u;
    DWORD ebx1 = 0u;

    *out_apic_id = 0u;
    cpu_cpuid(0u, &max_leaf, NULL, NULL, NULL);
    if (max_leaf < 1u) {
        return 0;
    }
    cpu_cpuid(1u, NULL, &ebx1, NULL, NULL);
    *out_apic_id = (ebx1 >> 24) & 0xFFu;
    return 1;
}

static int atomic_claim_unique_bit(volatile bench_mask_t *mask_ptr, bench_mask_t bit_mask) {
    for (;;) {
        bench_mask_t cur = *mask_ptr;
        bench_mask_t next;
        if ((cur & bit_mask) != (bench_mask_t)0u) {
            return 0;
        }
        next = cur | bit_mask;
        if (atomic_cas_mask(mask_ptr, next, cur) == cur) {
            return 1;
        }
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

static int map_worker_status_to_rc(DWORD wst) {
    switch (wst) {
    case WST_AFFINITY_DRIFT: return RC_WORKER_AFFINITY_DRIFT;
    case WST_NO_CPUID:       return RC_NO_CPUID;
    case WST_APIC_DRIFT:     return RC_APIC_DRIFT;
    case WST_DUP_MASK:       return RC_INTERLOCKED_MASK;
    default:                 return RC_WORKER_EXIT;
    }
}

/* --- Native per-processor worker thread --- */

static DWORD WINAPI worker_proc(LPVOID param) {
    WorkerSlot *w = (WorkerSlot *)param;
    WorkerRounds *wr = &g_worker_rounds[w->index];
    bench_mask_t my_mask = w->expected_mask;
    DWORD task_start = w->task_start;
    DWORD task_end = w->task_end;
    DWORD rounds = w->rounds_target;
    DWORD apic_before = 0u;
    DWORD apic_cur = 0u;
    ULONGLONG last_xor = 0ULL;
    ULONGLONG total_sum = 0ULL;
    DWORD done_tasks = 0u;
    DWORD done_rounds = 0u;
    DWORD r, t;

    /* Pre-launch affinity and APIC verification (outside timed window). */
    if (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)my_mask) != (DWORD_PTR)my_mask) {
        atomic_xchg32(&w->status, WST_AFFINITY_DRIFT);
        atomic_xchg32(&g_abort_flag, 1);
        SetEvent(g_ready_event);
        return WST_AFFINITY_DRIFT;
    }
    w->observed_tid = GetCurrentThreadId();

    if (!read_apic_id(&apic_before)) {
        w->cpuid_ok = 0u;
        atomic_xchg32(&w->status, WST_NO_CPUID);
        atomic_xchg32(&g_abort_flag, 1);
        SetEvent(g_ready_event);
        return WST_NO_CPUID;
    }
    w->cpuid_ok = 1u;
    w->apic_id = apic_before;

    if (!atomic_claim_unique_bit(&g_ready_mask, my_mask)) {
        atomic_xchg32(&w->status, WST_DUP_MASK);
        atomic_xchg32(&g_abort_flag, 1);
        SetEvent(g_ready_event);
        return WST_DUP_MASK;
    }
    w->ready_claimed = 1u;

    /* Last ready worker notifies main thread; zero spin-wait. */
    if (atomic_inc32(&g_ready_count) == (LONG)g_target) {
        SetEvent(g_ready_event);
    }

    /* Park cleanly on manual-reset start event until start marker flushes. */
    if (WaitForSingleObject(g_start_event, g_worker_timeout_ms) != WAIT_OBJECT_0 ||
        g_abort_flag != 0) {
        atomic_xchg32(&w->status, WST_ABORTED);
        return WST_ABORTED;
    }

    /*
     * Timed strong-scaling compute phase: zero locks, zero atomics, zero I/O,
     * zero idle waits between rounds. Reloading volatile w->seed each round
     * prevents hoisting or folding run_task() across the 64 sustained rounds.
     */
    for (r = 0u; r < rounds; r++) {
        DWORD round_seed = w->seed;
        ULONGLONG rx = 0ULL;
        ULONGLONG rs = 0ULL;
#if defined(__GNUC__)
        __asm__ __volatile__ ("" : "+r"(round_seed) : : "memory");
#endif
        for (t = task_start; t < task_end; t++) {
            ULONGLONG d = run_task(round_seed, t);
            rx ^= d;
            rs += d;
            done_tasks++;
        }
        wr->xor_acc[r] = rx;
        wr->sum_acc[r] = rs;
        last_xor = rx;
        total_sum += rs;
        done_rounds++;

        if (r + 1u < rounds) {
            if (!read_apic_id(&apic_cur) || apic_cur != apic_before) {
                atomic_xchg32(&w->status, WST_APIC_DRIFT);
                return WST_APIC_DRIFT;
            }
        }
    }

    w->xor_acc = last_xor;
    w->sum_acc = total_sum;
    w->tasks_done = done_tasks;
    w->rounds_done = done_rounds;

    /* Post-work affinity and APIC stability verification. */
    if (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)my_mask) != (DWORD_PTR)my_mask) {
        atomic_xchg32(&w->status, WST_AFFINITY_DRIFT);
        return WST_AFFINITY_DRIFT;
    }
    if (!read_apic_id(&apic_cur) || apic_cur != apic_before) {
        atomic_xchg32(&w->status, WST_APIC_DRIFT);
        return WST_APIC_DRIFT;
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

static int verify_single_worker(DWORD i, DWORD exit_code, DWORD expected_rounds, int *out_err_rc) {
    const WorkerSlot *w = &g_workers[i];
    const WorkerRounds *wr = &g_worker_rounds[i];
    DWORD exp_start = (i * BENCH_TOTAL_TASKS) / g_target;
    DWORD exp_end = ((i + 1u) * BENCH_TOTAL_TASKS) / g_target;
    DWORD exp_tasks = expected_rounds * (exp_end - exp_start);
    ULONGLONG sum_check = 0ULL;
    DWORD r;

    if (exit_code != WST_OK) {
        *out_err_rc = map_worker_status_to_rc(exit_code);
        return 0;
    }
    if (w->status != WST_OK) {
        *out_err_rc = map_worker_status_to_rc((DWORD)w->status);
        return 0;
    }
    if (w->index != i || w->expected_mask != cpu_bit_mask(i)) {
        *out_err_rc = RC_WORKER_BAD_DIGEST;
        return 0;
    }
    if (w->observed_tid == 0u || w->observed_tid != g_thread_ids[i]) {
        *out_err_rc = RC_WORKER_DUP_TID;
        return 0;
    }
    if (w->ready_claimed != 1u || w->done_claimed != 1u) {
        *out_err_rc = RC_INTERLOCKED_MASK;
        return 0;
    }
    if (w->cpuid_ok != 1u) {
        *out_err_rc = RC_NO_CPUID;
        return 0;
    }
    if (w->rounds_target != expected_rounds || w->rounds_done != expected_rounds ||
        w->task_start != exp_start || w->task_end != exp_end ||
        w->tasks_done != exp_tasks) {
        *out_err_rc = RC_TASK_COUNT;
        return 0;
    }
    for (r = 0u; r < expected_rounds; r++) {
        sum_check += wr->sum_acc[r];
    }
    if (w->sum_acc != sum_check ||
        w->xor_acc != wr->xor_acc[expected_rounds - 1u]) {
        *out_err_rc = RC_WORKER_BAD_DIGEST;
        return 0;
    }
    return 1;
}

/* --- Freestanding entry point --- */

void entry(void) {
    UINT prev_err_mode;
    OSVERSIONINFOEXA osvi;
    SYSTEM_INFO si;
    DWORD_PTR proc_mask = (DWORD_PTR)0u;
    DWORD_PTR sys_mask = (DWORD_PTR)0u;
    bench_mask_t sys_expected_mask = (bench_mask_t)0u;
    bench_mask_t target_mask = (bench_mask_t)0u;
    const BenchModeConfig *mode = &g_mode_single;
    DWORD start_tick;
    DWORD work_start_tick = 0u;
    DWORD work_elapsed_ms = 0u;
    DWORD elapsed_ms = 0u;
    DWORD actual_count = 0u;
    DWORD workers_ok = 0u;
    DWORD unique_apics = 0u;
    DWORD total_tasks = 0u;
    DWORD expected_rounds = BENCH_SINGLE_ROUNDS;
    DWORD rounds_ok = 0u;
    ULONGLONG combined_xor = 0ULL;
    ULONGLONG combined_sum = 0ULL;
    ULONGLONG aggregate_sum = 0ULL;
    ULONGLONG worker_sum_total = 0ULL;
    DWORD apic_seen[8];
    DWORD created_count = 0u;
    DWORD resumed_count = 0u;
    DWORD parsed_target = 0u;
    DWORD run_seed;
    DWORD i, j;
    int cli_ok = 0;
    int sustain_mode = 0;
    int rc = RC_OK;
    int cleanup_ok = 1;
    int sta_eligible = 0;

    prev_err_mode = SetErrorMode(SEM_FAILCRITICALERRORS |
                                 SEM_NOGPFAULTERRORBOX |
                                 SEM_NOOPENFILEERRORBOX);
    start_tick = GetTickCount();

    zero_bytes(g_workers, (DWORD)sizeof(g_workers));
    zero_bytes(g_worker_rounds, (DWORD)sizeof(g_worker_rounds));
    zero_bytes(g_threads, (DWORD)sizeof(g_threads));
    zero_bytes(g_thread_ids, (DWORD)sizeof(g_thread_ids));
    zero_bytes(apic_seen, (DWORD)sizeof(apic_seen));
    g_ready_event = NULL;
    g_start_event = NULL;
    g_target = 0u;
    g_worker_timeout_ms = BENCH_WORKER_TIMEOUT_MS;
    g_abort_flag = 0;
    g_ready_count = 0;
    g_completed_count = 0;
    g_ready_mask = (bench_mask_t)0u;
    g_done_mask = (bench_mask_t)0u;

    /* Parse CLI early to select marker set while preserving RC_BAD_OS precedence. */
    cli_ok = parse_cli_cmdline(GetCommandLineA(), &parsed_target, &sustain_mode);
    mode = sustain_mode ? &g_mode_sustain : &g_mode_single;
    expected_rounds = mode->rounds;
    g_worker_timeout_ms = mode->worker_timeout_ms;

    /* 1. Verify Windows XP Pro x64 Edition SP2 (NT 5.2 Workstation) and CLI. */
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
    if (!cli_ok) {
        rc = RC_BAD_ARGS;
        goto cleanup;
    }
    g_target = parsed_target;

    /* 2. Require C:\GXP directory and absence of this mode's .STA markers. */
    if (!dir_exists(STA_DIR_PATH)) {
        rc = RC_NO_STA_DIR;
        goto cleanup;
    }
    if (!all_sta_absent(mode)) {
        rc = RC_STA_EXISTS;
        goto cleanup;
    }
    sta_eligible = 1;

    /* 3. Verify AMD64 architecture, logical CPU count, and 64-bit affinity mask. */
    zero_bytes(&si, (DWORD)sizeof(si));
    GetSystemInfo(&si);
    actual_count = si.dwNumberOfProcessors;
    if (si.wProcessorArchitecture != PROCESSOR_ARCHITECTURE_AMD64) {
        rc = RC_BAD_ARCH;
        goto cleanup;
    }
    if (actual_count < g_target || actual_count > BENCH_MAX_CPUS) {
        rc = RC_CPU_COUNT_MISMATCH;
        goto cleanup;
    }

    sys_expected_mask = expected_mask_for_count(actual_count);
    target_mask = expected_mask_for_count(g_target);
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &sys_mask)) {
        rc = RC_AFFINITY_QUERY;
        goto cleanup;
    }
    if ((bench_mask_t)sys_mask == (bench_mask_t)0u ||
        popcount_mask((bench_mask_t)sys_mask) != actual_count ||
        (bench_mask_t)sys_mask != sys_expected_mask) {
        rc = RC_SYS_AFFINITY_MISMATCH;
        goto cleanup;
    }
    if (proc_mask != sys_mask ||
        ((bench_mask_t)proc_mask & target_mask) != target_mask) {
        rc = RC_PROC_AFFINITY_RESTRICTED;
        goto cleanup;
    }

    /* 4. Create synchronization events and N pinned suspended workers. */
    g_ready_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_start_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (g_ready_event == NULL || g_start_event == NULL) {
        rc = RC_EVENT_CREATE;
        goto cleanup;
    }

    run_seed = g_bench_seed;
    for (i = 0u; i < g_target; i++) {
        bench_mask_t bit_mask = cpu_bit_mask(i);
        g_workers[i].index = i;
        g_workers[i].expected_mask = bit_mask;
        g_workers[i].task_start = (i * BENCH_TOTAL_TASKS) / g_target;
        g_workers[i].task_end = ((i + 1u) * BENCH_TOTAL_TASKS) / g_target;
        g_workers[i].seed = run_seed;
        g_workers[i].rounds_target = expected_rounds;
        g_workers[i].rounds_done = 0u;
        g_workers[i].status = WST_PENDING;

        g_threads[i] = CreateThread(NULL, BENCH_WORKER_STACK_BYTES, worker_proc,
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
        if (ResumeThread(g_threads[i]) != 1u) {
            rc = RC_THREAD_RESUME;
            goto cleanup;
        }
        resumed_count++;
    }

    /* 5. Wait for all N workers to verify affinity/APIC on their CPUs and park. */
    {
        DWORD ready_rc = WaitForSingleObject(g_ready_event, mode->ready_timeout_ms);
        if (ready_rc == WAIT_TIMEOUT) {
            rc = RC_READY_TIMEOUT;
            goto cleanup;
        }
        if (ready_rc != WAIT_OBJECT_0) {
            rc = RC_WAIT_FAIL;
            goto cleanup;
        }
        if (g_abort_flag != 0 || g_ready_count != (LONG)g_target ||
            g_ready_mask != target_mask) {
            int first_err = RC_OK;
            for (i = 0u; i < g_target; i++) {
                LONG st = g_workers[i].status;
                if (st != WST_PENDING && st != WST_OK && st != WST_ABORTED) {
                    first_err = map_worker_status_to_rc((DWORD)st);
                    break;
                }
            }
            rc = (first_err != RC_OK) ? first_err : RC_INTERLOCKED_COUNT;
            goto cleanup;
        }
    }

    /* 6. Emit mode start marker immediately before releasing workers, then join. */
    if (!write_sta_code(mode->start_path, mode->start_key, 0u)) {
        rc = RC_STA_WRITE;
        goto cleanup;
    }
    work_start_tick = GetTickCount();
    if (!SetEvent(g_start_event)) {
        rc = RC_EVENT_SIGNAL;
        goto cleanup;
    }

    {
        DWORD wait_rc = WaitForMultipleObjects(g_target, g_threads, TRUE,
                                               mode->worker_timeout_ms);
        if (wait_rc == WAIT_TIMEOUT) {
            atomic_xchg32(&g_abort_flag, 1);
            rc = RC_WAIT_TIMEOUT;
            for (i = 0u; i < created_count; i++) {
                if (WaitForSingleObject(g_threads[i], 0u) != WAIT_OBJECT_0) {
                    TerminateThread(g_threads[i], WST_TIMEOUT);
                    WaitForSingleObject(g_threads[i], BENCH_TERM_WAIT_MS);
                }
            }
            goto cleanup;
        }
        if ((DWORD)(wait_rc - WAIT_OBJECT_0) >= g_target) {
            atomic_xchg32(&g_abort_flag, 1);
            rc = RC_WAIT_FAIL;
            goto cleanup;
        }
    }
    work_elapsed_ms = (DWORD)(GetTickCount() - work_start_tick);

    /* Emit mode end marker immediately once all N workers have joined. */
    if (!write_sta_code(mode->end_path, mode->end_key, 0u)) {
        rc = RC_STA_WRITE;
        goto cleanup;
    }

    /* 7. Validate worker exits, affinity, APIC uniqueness, task count, and every round. */
    {
        int first_worker_err = RC_OK;

        for (i = 0u; i < g_target; i++) {
            DWORD exit_code = WST_PENDING;
            int w_err = RC_OK;
            if (!GetExitCodeThread(g_threads[i], &exit_code)) {
                if (first_worker_err == RC_OK) {
                    first_worker_err = RC_WORKER_EXIT;
                }
                continue;
            }
            if (!verify_single_worker(i, exit_code, expected_rounds, &w_err)) {
                if (first_worker_err == RC_OK) {
                    first_worker_err = w_err;
                }
                continue;
            }
            workers_ok++;
            total_tasks += g_workers[i].tasks_done;
            worker_sum_total += g_workers[i].sum_acc;
            record_apic_bit(apic_seen, g_workers[i].apic_id);
        }
        unique_apics = count_unique_apics(apic_seen);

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
        if (workers_ok != g_target) {
            rc = RC_WORKER_EXIT;
            goto cleanup;
        }
        if (g_ready_count != (LONG)g_target ||
            g_completed_count != (LONG)g_target) {
            rc = RC_INTERLOCKED_COUNT;
            goto cleanup;
        }
        if (g_ready_mask != target_mask || g_done_mask != target_mask) {
            rc = RC_INTERLOCKED_MASK;
            goto cleanup;
        }
        if (unique_apics != g_target) {
            rc = RC_APIC_NOT_UNIQUE;
            goto cleanup;
        }
        if (total_tasks != (expected_rounds * BENCH_TOTAL_TASKS)) {
            rc = RC_TASK_COUNT;
            goto cleanup;
        }
        if (!bench_validate_rounds(g_worker_rounds, g_target, expected_rounds,
                                   &combined_xor, &combined_sum, &aggregate_sum,
                                   &rounds_ok) ||
            rounds_ok != expected_rounds ||
            worker_sum_total != aggregate_sum) {
            rc = RC_WORKER_BAD_DIGEST;
            goto cleanup;
        }
    }

cleanup:
    /* 8. Deterministic teardown of all threads and events. */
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
            WaitForMultipleObjects(created_count, g_threads, TRUE, BENCH_ABORT_WAIT_MS);
            for (i = 0u; i < created_count; i++) {
                if (g_threads[i] != NULL &&
                    WaitForSingleObject(g_threads[i], 0u) != WAIT_OBJECT_0) {
                    TerminateThread(g_threads[i], WST_ABORTED);
                    WaitForSingleObject(g_threads[i], BENCH_TERM_WAIT_MS);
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
    if (g_ready_event != NULL) {
        if (!CloseHandle(g_ready_event)) {
            cleanup_ok = 0;
        }
        g_ready_event = NULL;
    }
    SetErrorMode(prev_err_mode);

    if (rc == RC_OK && !cleanup_ok) {
        rc = RC_CLEANUP_FAIL;
    }

    /* 9. Emit mode's RC marker last (0 on pass, nonzero <= 99 on failure). */
    if (rc != RC_NO_STA_DIR && rc != RC_STA_EXISTS) {
        int can_write = sta_eligible;
        if (!can_write) {
            can_write = dir_exists(STA_DIR_PATH) && all_sta_absent(mode);
        }
        if (can_write) {
            if (!write_sta_code(mode->rc_path, mode->rc_key, (DWORD)rc) && rc == RC_OK) {
                rc = RC_STA_WRITE;
            }
        } else if (rc == RC_OK) {
            rc = RC_STA_WRITE;
        }
    }

    elapsed_ms = (DWORD)(GetTickCount() - start_tick);

    /* 10. Emit allowlisted numeric-only stdout and exit deterministically. */
    out_kv_u32("RC", (DWORD)rc);
    out_kv_u32("PASS", (rc == RC_OK) ? 1u : 0u);
    out_kv_u32("SUSTAIN", sustain_mode ? 1u : 0u);
    out_kv_u32("TARGET", g_target);
    out_kv_u32("ROUNDS", expected_rounds);
    out_kv_u32("ROUNDS_OK", rounds_ok);
    out_kv_u32("CPUS", actual_count);
    out_kv_u32("WORKERS", workers_ok);
    out_kv_u32("APICIDS", unique_apics);
    out_kv_u32("TASKS", total_tasks);
    out_kv_u32("WORK_MS", work_elapsed_ms);
    out_kv_u32("ELAPSED_MS", elapsed_ms);
    out_kv_u32("XOR_HI", (DWORD)(combined_xor >> 32));
    out_kv_u32("XOR_LO", (DWORD)(combined_xor & 0xFFFFFFFFu));
    out_kv_u32("SUM_HI", (DWORD)(combined_sum >> 32));
    out_kv_u32("SUM_LO", (DWORD)(combined_sum & 0xFFFFFFFFu));

    ExitProcess((UINT)rc);
}

#endif /* !GXP_COREBENCH_WORKLOAD_ONLY */
