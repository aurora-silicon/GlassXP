# SPDX-License-Identifier: MIT
"""Audit the AMD64 benchmark binary and check single/sustained workloads on the host."""

import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

if not __debug__:
    raise SystemExit("Benchmark verification requires assertions enabled")
sys.path.insert(0, "tools")
from package import amd64_binary
from media.pe_audit import parse_pe_file, check_pe_compatibility

bin_path = pathlib.Path(os.environ["COREBENCH_BIN"])
src_path = pathlib.Path(os.environ["COREBENCH_SRC"])
rep_path = pathlib.Path(os.environ["COREBENCH_REPORT"])
cc64 = os.environ["CC64"]
objdump64 = os.environ["OBJDUMP64"]
nm64 = os.environ["NM64"]
host_cc = os.environ["HOST_CC"]
cflags = os.environ["COREBENCH_CFLAGS"].split()
ldflags = os.environ["COREBENCH_LDFLAGS"].split()

SINGLE_MARKERS = {
    "start": {"file": "C:\\GXP\\WORKSTRT.STA", "key": "workstart", "payload": "GXPN5V1 workstart=0\\r\\n"},
    "end":   {"file": "C:\\GXP\\WORKEND.STA",  "key": "workend",   "payload": "GXPN5V1 workend=0\\r\\n"},
    "rc":    {"file": "C:\\GXP\\WORKRC.STA",   "key": "workrc",    "payload": "GXPN5V1 workrc=<0..99>\\r\\n"},
}
SUSTAIN_MARKERS = {
    "start": {"file": "C:\\GXP\\LDSTRT.STA", "key": "loadstart", "payload": "GXPN5V1 loadstart=0\\r\\n"},
    "end":   {"file": "C:\\GXP\\LDEND.STA",  "key": "loadend",   "payload": "GXPN5V1 loadend=0\\r\\n"},
    "rc":    {"file": "C:\\GXP\\LDRC.STA",   "key": "loadrc",    "payload": "GXPN5V1 loadrc=<0..99>\\r\\n"},
}

# 1. PE32+ NT 5.2 ABI & import audit
raw = amd64_binary(bin_path)
bin_sha256 = hashlib.sha256(raw).hexdigest()
pe = parse_pe_file(bin_path, parse_imports=True, parse_abi=True)
issues = [(f.severity, f.code, f.message) for f in check_pe_compatibility(pe, "winxp_x64", ".exe")]
assert not issues, f"PE32+ compatibility issues: {issues}"
imports = sorted((imp.module, imp.name) for imp in pe.imports)
assert all(mod == "KERNEL32.DLL" for mod, _ in imports), f"Non-KERNEL32 imports: {imports}"
imp_names = [name for _, name in imports]
for forbidden in ("InterlockedIncrement", "InterlockedExchange", "InterlockedCompareExchange",
                  "InterlockedCompareExchange64", "GetTickCount64", "SetThreadGroupAffinity"):
    assert forbidden not in imp_names, f"Forbidden import present: {forbidden}"

# 2. Bit-for-bit reproducible cross-build check
with tempfile.TemporaryDirectory() as td:
    repro_bin = pathlib.Path(td) / "GXPCORE.EXE"
    subprocess.check_call([cc64, *cflags, *ldflags, "-o", str(repro_bin), str(src_path), "-lkernel32"])
    repro_sha = hashlib.sha256(repro_bin.read_bytes()).hexdigest()
    assert repro_sha == bin_sha256, f"Non-deterministic build: {repro_sha} != {bin_sha256}"

# 3. Verify distinct <=8.3 marker strings and absence of leaked host paths in the binary
seen_marker_files = set()
for mode_markers in (SINGLE_MARKERS, SUSTAIN_MARKERS):
    for entry in mode_markers.values():
        path_str = entry["file"]
        assert path_str.startswith("C:\\GXP\\"), f"Unexpected marker dir: {path_str}"
        leaf = path_str[len("C:\\GXP\\"):]
        assert re.fullmatch(r"[A-Z0-9]{1,8}\.STA", leaf), f"Marker not <=8.3 .STA: {leaf}"
        assert leaf not in seen_marker_files, f"Duplicate marker filename: {leaf}"
        seen_marker_files.add(leaf)
        assert (path_str.encode("ascii") + b"\x00") in raw, f"Missing marker path in binary: {path_str}"
        assert (entry["key"].encode("ascii") + b"\x00") in raw, f"Missing marker key in binary: {entry['key']}"
assert b"GXPN5V1 \x00" in raw, "Missing GXPN5V1 protocol prefix"
assert b"/sustain\x00" in raw, "Missing /sustain CLI token"
for leaked in (b"/Volumes/", b"/Users/", b"/home/"):
    assert leaked not in raw, f"Leaked host path prefix in binary: {leaked!r}"

# 4. Reject accidental runtime dependencies and vector instructions.
dis = subprocess.check_output([objdump64, "-d", str(bin_path)], text=True)
nm_out = subprocess.check_output([nm64, "-n", str(bin_path)], text=True)
syms = {}
for line in nm_out.splitlines():
    parts = line.split()
    if len(parts) == 3 and parts[1] in ("t", "T"):
        syms[parts[2]] = int(parts[0], 16)
for name in ("___chkstk_ms", "__chkstk_ms", "memset", "memcpy"):
    assert name not in syms, f"Unexpected runtime symbol: {name}"
assert re.search(r"\bcpuid\b", dis), "missing APIC identification"
assert not re.search(r"%(?:[xyz]mm|mm)\d+\b", dis), "unexpected SIMD register"

# The compiler can inline or unroll the worker. Do not depend on a specific
# number of branches, calls or CPUID instructions in its disassembly.
# 5. Run the actual workload, round validator, and CLI parser on the host at two optimization levels
host_driver = r'''#define GXP_COREBENCH_WORKLOAD_ONLY 1
#include <stdio.h>
#include <string.h>
#include "tools/lab/corebench.c"

static int test_cli_cases(void) {
    struct {
        const char *cmd;
        int         exp_ok;
        DWORD       exp_target;
        int         exp_sustain;
    } cases[] = {
        { "GXPCORE.EXE 1",                         1,  1u, 0 },
        { "GXPCORE.EXE 12\t ",                     1, 12u, 0 },
        { "GXPCORE.EXE 64",                        1, 64u, 0 },
        { "GXPCORE.EXE 12\t/Sustain\t",            1, 12u, 1 },
        { "\"C:\\Program Files\\GXPCORE.EXE\" 16 /sustain ", 1, 16u, 1 },
        { "GXPCORE.EXE 64 /sustain",               1, 64u, 1 },
        { "",                                      0,  0u, 0 },
        { "GXPCORE.EXE",                           0,  0u, 0 },
        { "GXPCORE.EXE 0",                         0,  0u, 0 },
        { "GXPCORE.EXE 04",                        0,  0u, 0 },
        { "GXPCORE.EXE 65",                        0,  0u, 0 },
        { "GXPCORE.EXE 100",                       0,  0u, 0 },
        { "GXPCORE.EXE 0 /sustain",                0,  0u, 1 },
        { "GXPCORE.EXE 04 /sustain",               0,  0u, 1 },
        { "GXPCORE.EXE 65 /sustain",               0,  0u, 1 },
        { "GXPCORE.EXE /sustain",                  0,  0u, 1 },
        { "GXPCORE.EXE /sustain 16",               0,  0u, 1 },
        { "GXPCORE.EXE 16 /sustain /sustain",      0,  0u, 1 },
        { "GXPCORE.EXE 16 /sustain2",              0,  0u, 0 },
        { "GXPCORE.EXE 16 --sustain",              0,  0u, 0 },
        { "GXPCORE.EXE 16/sustain",                0,  0u, 0 },
        { "GXPCORE.EXE 16x",                       0,  0u, 0 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        DWORD target = 999u;
        int sustain = -1;
        int ok = parse_cli_cmdline(cases[i].cmd, &target, &sustain);
        if (ok != cases[i].exp_ok || target != cases[i].exp_target || sustain != cases[i].exp_sustain) {
            fprintf(stderr, "CLI case %zu failed: ok=%d target=%u sustain=%d\n",
                    i, ok, (unsigned)target, sustain);
            return 0;
        }
    }
    return 1;
}

static WorkerRounds g_host_rounds[BENCH_MAX_CPUS];

static int run_partition_check(DWORD N, DWORD rounds, int require_even,
                               ULONGLONG *out_xor, ULONGLONG *out_sum, ULONGLONG *out_agg_sum) {
    volatile DWORD seed_slot = BENCH_SEED_INIT;
    DWORD total_calls = 0u;
    ULONGLONG last_xor = 0ULL, last_sum = 0ULL, agg_sum = 0ULL;
    DWORD rounds_ok = 0u;

    memset(g_host_rounds, 0, sizeof(g_host_rounds));
    for (DWORD r = 0u; r < rounds; r++) {
        unsigned char seen[BENCH_TOTAL_TASKS];
        memset(seen, 0, sizeof(seen));
        for (DWORD i = 0u; i < N; i++) {
            DWORD s = (i * BENCH_TOTAL_TASKS) / N;
            DWORD e = ((i + 1u) * BENCH_TOTAL_TASKS) / N;
            DWORD round_seed = seed_slot;
            ULONGLONG lx = 0ULL, ls = 0ULL;
#if defined(__GNUC__)
            __asm__ __volatile__ ("" : "+r"(round_seed) : : "memory");
#endif
            if (require_even && (e - s) != BENCH_TOTAL_TASKS / N) return 0;
            for (DWORD t = s; t < e; t++) {
                if (seen[t]) return 0;
                seen[t] = 1;
                ULONGLONG d = run_task(round_seed, t);
                lx ^= d;
                ls += d;
                total_calls++;
            }
            g_host_rounds[i].xor_acc[r] = lx;
            g_host_rounds[i].sum_acc[r] = ls;
        }
        for (DWORD t = 0u; t < BENCH_TOTAL_TASKS; t++) {
            if (!seen[t]) return 0;
        }
    }
    if (total_calls != rounds * BENCH_TOTAL_TASKS) return 0;
    if (!bench_validate_rounds(g_host_rounds, N, rounds, &last_xor, &last_sum, &agg_sum, &rounds_ok)) {
        return 0;
    }
    if (rounds_ok != rounds || last_xor != BENCH_EXPECTED_XOR || last_sum != BENCH_EXPECTED_SUM) {
        return 0;
    }
    if (agg_sum != ((ULONGLONG)rounds) * BENCH_EXPECTED_SUM) return 0;
    if (out_xor) *out_xor = last_xor;
    if (out_sum) *out_sum = last_sum;
    if (out_agg_sum) *out_agg_sum = agg_sum;
    return 1;
}

static int test_negative_round_validation(void) {
    ULONGLONG lx = 0ULL, ls = 0ULL, agg = 0ULL;
    DWORD rok = 0u;
    const DWORD bad_rounds[] = {0u, 31u, 63u};

    if (!run_partition_check(16u, BENCH_SUSTAIN_ROUNDS, 1, &lx, &ls, &agg)) return 0;

    /* Invalid bounds must be rejected. */
    if (bench_validate_rounds(g_host_rounds, 0u, BENCH_SUSTAIN_ROUNDS, &lx, &ls, &agg, &rok)) return 0;
    if (bench_validate_rounds(g_host_rounds, 65u, BENCH_SUSTAIN_ROUNDS, &lx, &ls, &agg, &rok)) return 0;
    if (bench_validate_rounds(g_host_rounds, 16u, 0u, &lx, &ls, &agg, &rok)) return 0;
    if (bench_validate_rounds(g_host_rounds, 16u, 65u, &lx, &ls, &agg, &rok)) return 0;

    for (size_t k = 0; k < sizeof(bad_rounds) / sizeof(bad_rounds[0]); k++) {
        DWORD br = bad_rounds[k];
        DWORD worker = (k == 0) ? 0u : 15u;

        /* Corrupt 1 bit of XOR in round br. */
        g_host_rounds[worker].xor_acc[br] ^= 1ULL;
        if (bench_validate_rounds(g_host_rounds, 16u, BENCH_SUSTAIN_ROUNDS, &lx, &ls, &agg, &rok) || rok != br) {
            return 0;
        }
        g_host_rounds[worker].xor_acc[br] ^= 1ULL;

        /* Corrupt 1 bit of SUM in round br. */
        g_host_rounds[worker].sum_acc[br] += 1ULL;
        if (bench_validate_rounds(g_host_rounds, 16u, BENCH_SUSTAIN_ROUNDS, &lx, &ls, &agg, &rok) || rok != br) {
            return 0;
        }
        g_host_rounds[worker].sum_acc[br] -= 1ULL;

        /* Simulate skipped/unexecuted round br on one worker (zeroed slot). */
        ULONGLONG saved_x = g_host_rounds[worker].xor_acc[br];
        ULONGLONG saved_s = g_host_rounds[worker].sum_acc[br];
        g_host_rounds[worker].xor_acc[br] = 0ULL;
        g_host_rounds[worker].sum_acc[br] = 0ULL;
        if (bench_validate_rounds(g_host_rounds, 16u, BENCH_SUSTAIN_ROUNDS, &lx, &ls, &agg, &rok) || rok != br) {
            return 0;
        }
        g_host_rounds[worker].xor_acc[br] = saved_x;
        g_host_rounds[worker].sum_acc[br] = saved_s;
    }

    /* Restored array must pass again cleanly. */
    if (!bench_validate_rounds(g_host_rounds, 16u, BENCH_SUSTAIN_ROUNDS, &lx, &ls, &agg, &rok) ||
        rok != BENCH_SUSTAIN_ROUNDS) {
        return 0;
    }
    return 1;
}

int main(void) {
    DWORD h[8], w[64];
    static const DWORD exp_abc[8] = {
        0xba7816bfu, 0x8f01cfeau, 0x414140deu, 0x5dae2223u,
        0xb00361a3u, 0x96177a9cu, 0xb410ff61u, 0xf20015adu
    };
    memset(w, 0, sizeof(w));
    for (int i = 0; i < 8; i++) h[i] = g_sha256_iv[i];
    w[0] = 0x61626380u; w[15] = 24u;
    sha256_compress(h, w);
    for (int i = 0; i < 8; i++) if (h[i] != exp_abc[i]) return 1;

    if (!test_cli_cases()) return 2;

    const DWORD even_ns[] = {1, 2, 4, 8, 12, 16, 32, 64};
    const DWORD odd_ns[]  = {3, 5, 7, 15, 63};
    ULONGLONG lx = 0ULL, ls = 0ULL, sustain_agg = 0ULL;

    for (size_t ni = 0; ni < sizeof(even_ns)/sizeof(even_ns[0]); ni++) {
        if (!run_partition_check(even_ns[ni], BENCH_SINGLE_ROUNDS, 1, &lx, &ls, NULL)) return 3;
    }
    for (size_t ni = 0; ni < sizeof(odd_ns)/sizeof(odd_ns[0]); ni++) {
        if (!run_partition_check(odd_ns[ni], BENCH_SINGLE_ROUNDS, 0, &lx, &ls, NULL)) return 4;
    }
    for (size_t ni = 0; ni < sizeof(even_ns)/sizeof(even_ns[0]); ni++) {
        if (!run_partition_check(even_ns[ni], BENCH_SUSTAIN_ROUNDS, 1, &lx, &ls, &sustain_agg)) return 5;
    }
    if (!run_partition_check(5u, BENCH_SUSTAIN_ROUNDS, 0, &lx, &ls, &sustain_agg)) return 6;
    if (!run_partition_check(15u, BENCH_SUSTAIN_ROUNDS, 0, &lx, &ls, &sustain_agg)) return 7;
    if (!test_negative_round_validation()) return 8;

    printf("0x%016llx 0x%016llx 0x%016llx %u %u %u\n",
           (unsigned long long)BENCH_EXPECTED_XOR,
           (unsigned long long)BENCH_EXPECTED_SUM,
           (unsigned long long)sustain_agg,
           BENCH_TOTAL_TASKS,
           BENCH_BLOCKS_PER_TASK,
           BENCH_SUSTAIN_ROUNDS);
    return 0;
}
'''

host_checks = {}
with tempfile.TemporaryDirectory() as td:
    drv = pathlib.Path(td) / "verify_workload.c"
    drv.write_text(host_driver, encoding="ascii")
    for opt in ("-O0", "-O2"):
        exe = pathlib.Path(td) / f"verify{opt}"
        subprocess.check_call([host_cc, opt, "-Wall", "-Wextra", "-Werror", "-I.", str(drv), "-o", str(exe)])
        out = subprocess.check_output([str(exe)], text=True).strip().split()
        expected_xor, expected_sum, sustain_agg_sum = out[0], out[1], out[2]
        total_tasks, blocks_per_task, sustain_rounds = map(int, out[3:])
        total_blocks = total_tasks * blocks_per_task
        sustain_total_tasks = total_tasks * sustain_rounds
        sustain_total_blocks = total_blocks * sustain_rounds
        host_checks[opt] = {
            "fips_abc_ok": True,
            "cli_cases_ok": True,
            "negative_round_checks_ok": True,
            "partitions_ok": [1, 2, 4, 8, 12, 16, 32, 64],
            "non_divisor_partitions_ok": [3, 5, 7, 15, 63],
            "sustain_partitions_ok": [1, 2, 4, 8, 12, 16, 32, 64, 5, 15],
            "sustain_rounds": sustain_rounds,
            "expected_xor": expected_xor,
            "expected_sum": expected_sum,
            "expected_sustain_aggregate_sum": sustain_agg_sum,
        }

assert host_checks["-O0"]["expected_xor"] == host_checks["-O2"]["expected_xor"]
assert host_checks["-O0"]["expected_sum"] == host_checks["-O2"]["expected_sum"]
assert host_checks["-O0"]["expected_sustain_aggregate_sum"] == host_checks["-O2"]["expected_sustain_aggregate_sum"]

report = {
    "schema_version": 2,
    "binary": str(bin_path),
    "source": str(src_path),
    "source_sha256": hashlib.sha256(src_path.read_bytes()).hexdigest(),
    "binary_sha256": bin_sha256,
    "binary_size": len(raw),
    "reproducible_build": True,
    "pe32_plus": {
        "machine": f"0x{pe.machine:04x}",
        "magic": f"0x{pe.magic:04x}",
        "subsystem": pe.subsystem,
        "os_version": list(pe.os_version),
        "subsystem_version": list(pe.subsystem_version),
        "timestamp": pe.timestamp,
        "checksum_valid": pe.checksum_valid,
        "entry_point_rva": f"0x{pe.entry_point_rva:x}",
        "compatibility_issues": issues,
        "import_count": len(imports),
        "imports": [f"{m}!{n}" for m, n in imports],
    },
    "markers": {
        k: {"file": v["file"], "payload": v["payload"]}
        for k, v in SINGLE_MARKERS.items()
    },
    "sustain_markers": {
        k: {"file": v["file"], "payload": v["payload"]}
        for k, v in SUSTAIN_MARKERS.items()
    },
    "workload": {
        "kernel": "FIPS 180-4 SHA-256 chained block compression (pure baseline integer x86-64)",
        "total_tasks": total_tasks,
        "blocks_per_task": blocks_per_task,
        "total_blocks": total_blocks,
        "sustain_rounds": sustain_rounds,
        "sustain_total_tasks": sustain_total_tasks,
        "sustain_total_blocks": sustain_total_blocks,
        "per_worker": {
            str(n): {"tasks": total_tasks // n, "blocks": total_blocks // n}
            for n in (4, 8, 12, 16)
        },
        "expected_xor": host_checks["-O2"]["expected_xor"],
        "expected_sum": host_checks["-O2"]["expected_sum"],
        "expected_sustain_aggregate_sum": host_checks["-O2"]["expected_sustain_aggregate_sum"],
    },
    "binary_markers_verified": True,
    "scalar_code_checked": True,
    "cli_checks_passed": True,
    "negative_round_checks_passed": True,
    "host_workload_checks": host_checks,
    "passed": True,
}
os.umask(0o077)
rep_path.parent.mkdir(parents=True, exist_ok=True)
rep_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
print(
    f"VERIFIED {bin_path} sha256={bin_sha256} "
    f"single_blocks={total_blocks} sustain_blocks={sustain_total_blocks} "
    f"rounds={sustain_rounds} report={rep_path}"
)
