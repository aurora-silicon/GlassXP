# CPU scaling and sustained exercise on Windows XP Professional x64 SP2

[GXPCORE.EXE](corebench.c) gives each configuration the same integer work.
One round divides 192 tasks of 100 chained SHA-256 compression blocks among
pinned workers. Four, eight, twelve and sixteen workers each get 48, 24, 16
and 12 tasks per round respectively. Every round must finish all 19,200 blocks
and match the same XOR and sum of the task outputs.

Two modes are built into the same native AMD64 binary:

- **Short scaling run (`GXPCORE.EXE <N>`)**: runs 1 round (192 tasks,
  19,200 blocks) with unchanged timing and digest.
- **Opt-in sustained CPU exercise (`GXPCORE.EXE <N> /sustain`)**: runs 64
  fixed rounds back-to-back across the same pinned worker team (12,288 tasks,
  1,228,800 blocks) with no idle waits between rounds, per-round APIC ID
  stability checks, aggregate validation of every round, and longer bounded
  timeouts. The [J516c record](../../docs/j516c.md#sustained-load-and-gaming)
  reports 111.65 seconds on 12P and 135.17–135.99 seconds on 12P + 4E.

The test exercises CPU scheduling and scalar integer execution. Game
performance requires a separate test.

## Build and stage

Run from the repository root with a private, powered-off ACPI checkpoint.

```sh
umask 077
make -f tools/lab/corebench.mk verify PYTHON=python3.12
make xp64 PYTHON=python3.12
python3.12 -B tools/lab/stage.py xp64 "$CHECKPOINT" "$ISO" "$DEST" \
  --smp-probe 16 --sustain
```

Use `--core-bench` in place of `--sustain` for a single round. See
[sustained load and gaming](../../docs/smp.md#sustained-load-and-gaming)
to add Direct3D, OpenGL and GLQuake to the same boot.

The build produces `build/x64/GXPCORE.EXE` and `build/x64/corebench-report.json`.
The [host verifier](verify_corebench.py) checks reproducible builds, NT 5.2
imports, scalar code generation, marker strings, CLI parsing, negative round
validation and identical work for both 1-round and 64-round modes at two
optimization levels. Pair the disk with the matching
[physical core firmware](../../docs/smp.md#physical-cores-on-xp-x64). Each
trial needs a new disk copy to rule out stale results.

## What can invalidate a result

- XP must expose the requested affinity mask. The launcher starts the SMP
  probe first. The benchmark pins each suspended thread before resuming it
  and checks its affinity and APIC ID before and after computation (plus after
  every round in `/sustain` mode).
- Kernel events synchronize the workers. Thread creation precedes timing.
  In `/sustain` mode, workers run all 64 rounds continuously with no sleeps,
  locks, atomics, I/O or per-round barrier waits between rounds.
  The interval includes waking workers, joining them and marker I/O.
  The firmware reads its own clock at the disk writes. Guest timeouts still
  use Windows timers (`30 s` ready / `120 s` compute for a single run;
  `60 s` ready / `1200 s` compute for `/sustain`).
- Every round must yield XOR `0x2DB92C8A03C3DC87` and sum `0x80A6AED1FEAEFB99`
  (with 64-round aggregate sum `0x29ABB47FABBEE640` mod 2^64).
  Use the same executable hash across runs. A start and end timestamp
  without a successful final result cannot establish throughput.
- Fresh, write-through markers distinguish guest failure from a missing or
  incomplete run. Keep the shell result separate from CPU correctness.

## Command-line interface

```text
GXPCORE.EXE <N>
GXPCORE.EXE <N> /sustain
```

- `<N>` is a single base-10 logical CPU / worker count (`4`, `8`, `12`, `16`;
  any integer in `1..64` without leading zero is accepted).
- `/sustain` is an optional second token (matched ASCII case-insensitively)
  selecting the 64-round sustained CPU exercise and its distinct `LD*.STA`
  markers. Trailing horizontal whitespace is accepted; any other extra or
  malformed token fails with `RC_BAD_ARGS` (`11`).
- Requires Windows XP Professional x64 Edition SP2 (`NT 5.2` Workstation),
  `PROCESSOR_ARCHITECTURE_AMD64`, at least `<N>` online logical processors
  with contiguous `sys_mask` and unrestricted `proc_mask == sys_mask`, and
  pins workers `0..N-1` to single-CPU masks `1ULL << i`.

## Exact `.STA` marker protocol

All marker files are short `<= 8.3` names under `C:\GXP` written with
`CREATE_NEW | FILE_FLAG_WRITE_THROUGH` + `FlushFileBuffers` + `CloseHandle`.
Each mode checks absence of **only** its own three files before starting, so
single-run and sustained runs emit disjoint marker sets.

### Single run (`GXPCORE.EXE <N>`)

| Order | File | Payload (exact bytes) | Timing / semantics |
| ---: | --- | --- | --- |
| 1 | `C:\GXP\WORKSTRT.STA` | `GXPN5V1 workstart=0\r\n` | Emitted immediately before `SetEvent(g_start_event)` after all `N` pinned workers are ready and parked. |
| 2 | `C:\GXP\WORKEND.STA` | `GXPN5V1 workend=0\r\n` | Emitted immediately after `WaitForMultipleObjects` joins all `N` workers. |
| 3 | `C:\GXP\WORKRC.STA` | `GXPN5V1 workrc=<0..99>\r\n` | Emitted last after affinity/APIC/digest verification and handle teardown (`0` on full pass, nonzero `<= 99` on failure). |

### Sustained run (`GXPCORE.EXE <N> /sustain`)

| Order | File | Payload (exact bytes) | Timing / semantics |
| ---: | --- | --- | --- |
| 1 | `C:\GXP\LDSTRT.STA` | `GXPN5V1 loadstart=0\r\n` | Emitted immediately before `SetEvent(g_start_event)` after all `N` pinned workers are ready and parked. |
| 2 | `C:\GXP\LDEND.STA` | `GXPN5V1 loadend=0\r\n` | Emitted immediately after `WaitForMultipleObjects` joins all `N` workers across all 64 rounds. |
| 3 | `C:\GXP\LDRC.STA` | `GXPN5V1 loadrc=<0..99>\r\n` | Emitted last after affinity/APIC verification, aggregate validation of all 64 rounds, and handle teardown (`0` on full pass, nonzero `<= 99` on failure). |

If pre-flight fails before the start marker (other than missing `C:\GXP` or
pre-existing `.STA` files for the active mode), only the mode's RC marker
(`WORKRC.STA` or `LDRC.STA`) is emitted with the failure code. If workers fail
to join (e.g., timeout), the end marker is omitted and the RC marker records
the failure code.

## Exit codes (`WORKRC.STA` / `LDRC.STA` / process exit, all `0..99`)

| `rc` | Symbol | Meaning |
| ---: | --- | --- |
| `0` | `RC_OK` | Full pass across OS, affinity, APIC uniqueness/stability, task/round counts, golden digest of every round, teardown, and `.STA` flushes. |
| `10` | `RC_BAD_OS` | Not Windows XP Pro x64 Edition SP2 (`NT 5.2` Workstation SP2+). |
| `11` | `RC_BAD_ARGS` | Missing, extra, malformed, leading-zero, or out-of-range (`< 1` or `> 64`) argument, or invalid option token. |
| `12` | `RC_NO_STA_DIR` | `C:\GXP` missing or not a directory. |
| `13` | `RC_STA_EXISTS` | One or more `.STA` marker files for the active mode already existed. |
| `20` | `RC_BAD_ARCH` | `GetSystemInfo` did not report `PROCESSOR_ARCHITECTURE_AMD64`. |
| `21` | `RC_CPU_COUNT_MISMATCH` | Fewer than `N` (or `> 64`) logical processors reported by `GetSystemInfo`. |
| `22` | `RC_AFFINITY_QUERY` | `GetProcessAffinityMask` failed. |
| `23` | `RC_SYS_AFFINITY_MISMATCH` | System affinity mask did not match contiguous `0..actual_count-1`. |
| `24` | `RC_PROC_AFFINITY_RESTRICTED` | Process affinity mask did not match full system mask. |
| `30` | `RC_EVENT_CREATE` | `CreateEventA` failed. |
| `31` | `RC_THREAD_CREATE` | `CreateThread` failed. |
| `32` | `RC_THREAD_AFFINITY` | `SetThreadAffinityMask` failed on a suspended worker. |
| `33` | `RC_THREAD_RESUME` | `ResumeThread` failed or returned suspend count `!= 1`. |
| `34` | `RC_EVENT_SIGNAL` | `SetEvent(g_start_event)` failed. |
| `35` | `RC_WAIT_TIMEOUT` | Compute join timeout expired (`120 s` single run, `1200 s` `/sustain`). |
| `36` | `RC_WAIT_FAIL` | `WaitForSingleObject` / `WaitForMultipleObjects` returned an error. |
| `37` | `RC_READY_TIMEOUT` | Pre-launch ready barrier timeout expired (`30 s` single run, `60 s` `/sustain`). |
| `40` | `RC_WORKER_EXIT` | Unexpected worker exit status or `GetExitCodeThread` failure. |
| `41` | `RC_WORKER_AFFINITY_DRIFT` | Worker affinity mask drifted before or after work. |
| `42` | `RC_WORKER_BAD_DIGEST` | Combined 128-bit `(XOR, SUM)` digest of any round (or aggregate sum) mismatched golden reference. |
| `43` | `RC_WORKER_DUP_TID` | Duplicate or mismatched worker thread ID. |
| `44` | `RC_INTERLOCKED_COUNT` | Ready or completion atomic count mismatched `N`. |
| `45` | `RC_INTERLOCKED_MASK` | Duplicate or incomplete atomic ready/done bitmask. |
| `46` | `RC_TASK_COUNT` | Worker or aggregate completed task/round count mismatched (`192` single run, `12,288` across `64` rounds for `/sustain`). |
| `50` | `RC_NO_CPUID` | `CPUID` leaf 1 unavailable. |
| `51` | `RC_APIC_DRIFT` | Worker `CPUID(1).EBX[31:24]` Initial APIC ID changed during compute (checked per round in `/sustain` and post-work). |
| `52` | `RC_APIC_NOT_UNIQUE` | Fewer than `N` unique Initial APIC IDs observed across workers. |
| `60` | `RC_CLEANUP_FAIL` | `CloseHandle` failed during teardown. |
| `64` | `RC_STA_WRITE` | Failed to create, write, flush, or close a `C:\GXP\*.STA` marker file. |
