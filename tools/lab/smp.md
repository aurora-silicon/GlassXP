# Offline NT5 User-Space SMP CPU Probes (`GXPSMP.EXE` & `GXPSMP64.EXE`)

[`smp.c`](smp.c) is a single shared freestanding, no-CRT NT5 console SMP probe
source that builds two native targets:

- **`build/GXPSMP.EXE`** (i386 PE32, subsystem `5.0`, OS `5.0`): targets
  disposable offline Windows 2000 Professional SP4 (NT `5.0.2195`) and Windows
  XP Professional SP3 (NT `5.1.2600`) x86 lab guests (`1..32` logical CPUs,
  32-bit `DWORD_PTR` affinity masks).
- **`build/x64/GXPSMP64.EXE`** (AMD64 PE32+, subsystem `5.2`, OS `5.2`, via
  [`smp64.mk`](smp64.mk)): targets disposable offline Windows XP Professional
  x64 Edition SP2 (NT `5.2.3790` Workstation) lab guests (`1..64` logical CPUs,
  full 64-bit `DWORD_PTR` affinity masks up to and including `CPU63` =
  `0x8000000000000000`).

Given a single decimal target processor count (`1..32` for `GXPSMP.EXE`,
`1..64` for `GXPSMP64.EXE`), each binary verifies its target NT5 OS and native
architecture, checks `GetSystemInfo` processor count and full native-width
`GetProcessAffinityMask` availability, creates and pins one native Win32 thread
per logical processor via `SetThreadAffinityMask` before resuming, runs
deterministic per-thread computation and stack-survival checks across
time-sliced yields, validates atomic increment counters and unique processor
bitmasks, verifies stable `CPUID` leaf 1 Initial APIC IDs (`EBX[31:24]`) and
strict uniqueness across all `2..target` CPUs, fails closed on any mismatch or
timeout, and flushes four strict numeric status files under `C:\GXP\` in the
[`desktop.c`](desktop.c) `GXPN5V1` format.

No binaries, media, credentials, network I/O, Ring-3 port I/O, arbitrary
commands, or raw host/guest/CPU identifiers are used or emitted.

## Failure modes documented prior to code

1. **Implicit CRT, `libgcc`, stack-probe, or unsupported ISA instruction leaks**:
   - Compiling with `-Os -ffreestanding -fno-builtin -nostdlib` can synthesize
     `memset`/`memcpy`, `__chkstk_ms` (from stack frames `>= 4 KiB`),
     `__popcountsi2`/`__popcountdi2`, or post-baseline ISA instructions
     (i486+ `cmpxchg`/`xadd` on i386; SSE3/SSE4/POPCNT/BMI/AVX/CMPXCHG16B on
     baseline AMD64).
   - Mitigation: `volatile unsigned char *` byte zeroing, static 64-byte-aligned
     BSS storage for worker state and handle arrays (tiny stack frames), pure
     unsigned integer popcount loops, `-march=i386` (PE32) and
     `-march=x86-64 -mtune=generic -mno-red-zone` (PE32+), EFLAGS bit 21 (`ID`)
     guard before `cpuid` on i386, and `-nostdlib` link + disassembly audit.
2. **Missing `Interlocked*` exports on AMD64 `KERNEL32.DLL` vs i386 `KERNEL32.DLL`**:
   - On NT 5.0/5.1 x86, `KERNEL32.DLL` exports `InterlockedIncrement`,
     `InterlockedExchange`, and `InterlockedCompareExchange`, which keeps
     `GXPSMP.EXE` pure 80386 without emitting i486+ instructions or `libgcc`
     calls.
   - On Windows XP Professional x64 SP2 (AMD64), 64-bit `KERNEL32.DLL` does
     **not** export `InterlockedIncrement`, `InterlockedExchange`,
     `InterlockedCompareExchange`, or `InterlockedCompareExchange64` (Win64
     implements them solely as inline `LOCK` primitives). Importing them on x64
     fails to link or fails to load on XP x64.
   - Mitigation: Conditional atomic abstraction in [`smp.c`](smp.c): keep
     direct `KERNEL32.DLL` `Interlocked*` imports on `__i386__`, and emit
     baseline x86-64 `lock; xaddl`, `xchgl`, and 64-bit `lock; cmpxchgq`
     primitives directly on `__x86_64__` (zero `libgcc`, zero missing exports).
3. **Non-NT5 PE headers or post-target OS imports**:
   - Calling XP+/Vista+ APIs (`GetNativeSystemInfo`, `IsWow64Process`,
     `GetCurrentProcessorNumber`, `GetLogicalProcessorInformation`,
     `GetActiveProcessorCount`, `SetThreadGroupAffinity`, `GetTickCount64`) or
     UCRT/API-set symbols breaks Windows 2000 SP4 (`GXPSMP.EXE`) or Windows XP
     x64 SP2 (`GXPSMP64.EXE`) loading.
   - Mitigation:
     - `GXPSMP.EXE`: PE32 `I386`, `subsystem console:5.0`, OS version `5.0`,
       zero timestamp, no `DYNAMIC_BASE`, no `NX_COMPAT`, non-zero writable
       `.data` anchor (`BaseOfData != 0`), linking only Windows 2000 SP4 / XP
       SP3 `KERNEL32.dll` exports (31 imports). Audited against both original
       discs with [`../media/nt5_media_audit.py`](../media/nt5_media_audit.py).
     - `GXPSMP64.EXE`: PE32+ `AMD64`, `subsystem console:5.2`, OS version
       `5.2`, zero timestamp, no `HIGH_ENTROPY_VA`, no `DYNAMIC_BASE`,
       `NX_COMPAT` enabled, valid PE checksum, valid `.pdata`/`.xdata` Win64
       unwind tables, linking only Windows XP x64 SP2 `KERNEL32.dll` exports
       (28 imports; zero `USER32`/`MSVCRT`/`UCRT`/Vista+ imports).
4. **32-bit mask truncation and shift UB at `CPU31`, `CPU32..CPU63`, and `target == 32 / 64`**:
   - On Windows x64 (**LLP64**), `DWORD` and `LONG` remain 32 bits wide while
     `DWORD_PTR` / `ULONG_PTR` (`KAFFINITY`) is 64 bits wide. Casting
     `sys_mask`, `g_unique_mask`, `g_done_mask`, `arrival_seq_mask`, or
     `expected_mask` through `DWORD`/`LONG`, or shifting `1u << i` for
     `i >= 32` (including `CPU63`), truncates CPUs `32..63` or invokes C shift
     undefined behavior (`1u << 32`, `1ULL << 64`, signed `1 << 31`, signed
     `1LL << 63`).
   - Mitigation: Use `smp_mask_t` (`DWORD` on i386, `ULONG_PTR` on AMD64) for
     all processor bitmasks (`expected_mask`, `WorkerSlot.expected_mask`,
     `g_unique_mask`, `g_done_mask`, `arrival_seq_mask`), compute single-CPU
     bits via `((smp_mask_t)1u) << i` (so `CPU63` is `0x8000000000000000ULL`),
     return `~(smp_mask_t)0u` when `count >= SMP_MAX_CPUS`, use 64-bit
     `lock; cmpxchgq` on AMD64, and enforce compile-time width/bit assertions
     (`sizeof(smp_mask_t) == sizeof(DWORD_PTR)` and
     `sizeof(smp_mask_t) * 8 == SMP_MAX_CPUS`).
5. **`WaitForMultipleObjects` 64-handle boundary (`MAXIMUM_WAIT_OBJECTS == 64`)**:
   - Windows `WaitForMultipleObjects` accepts at most `MAXIMUM_WAIT_OBJECTS`
     (`64`) handles. Any target above `64` would fail with `WAIT_FAILED`.
   - Mitigation: `SMP_MAX_CPUS` is `64` on AMD64 (`32` on i386), enforced by a
     compile-time assertion `SMP_MAX_CPUS <= MAXIMUM_WAIT_OBJECTS`, and
     `WAIT_ABANDONED_0` (`0x80 = 128`) remains strictly `>= g_target` for all
     valid targets `1..64`.
6. **Thread executing on the wrong CPU prior to pinning**:
   - Starting a thread running and calling `SetThreadAffinityMask` afterward
     races with thread entry, allowing the worker to sample `CPUID` on CPU 0
     before migration.
   - Mitigation: Create all `target` threads with `CREATE_SUSPENDED`, pin each
     thread `i` to `cpu_bit_mask(i)` via `SetThreadAffinityMask` while
     suspended, resume all threads, release via a private manual-reset start
     event, and re-verify `SetThreadAffinityMask(GetCurrentThread(), mask) ==
     mask` inside each worker before `CPUID` and after every yield.
7. **Spin-barrier deadlock or starvation under time-sliced / preemptive execution**:
   - Busy-waiting until all `target` threads run simultaneously can deadlock or
     starve on single-core-multiplexed, emulated, or preemptively time-sliced
     SMP environments.
   - Mitigation: Zero spin barriers. Workers release from a kernel event,
     voluntarily yield with `Sleep(1)` and `Sleep(0)` between deterministic
     work phases, and the main thread waits in kernel
     `WaitForMultipleObjects(target, handles, TRUE, 30000)`.
8. **Wedged secondary CPU / lost IPI / infinite hang**:
   - If an application processor (AP) hangs or stops servicing scheduler ticks,
     a thread pinned to that CPU will never finish.
   - Mitigation: Bounded `30000 ms` timeout on `WaitForMultipleObjects`. On
     `WAIT_TIMEOUT`, signal an atomic abort flag, inspect only workers that
     already exited (`WaitForSingleObject(h, 0) == WAIT_OBJECT_0`) to record
     accurate partial `smpwork` and `smpids` without racing hung threads,
     terminate wedged worker threads, flush all four `.STA` files with
     `smp=35`, and exit `35`.
9. **Broken SMP atomics, cache coherence, or cross-thread context corruption**:
   - Faulty `LOCK` semantics or SMP context switches can drop increments, allow
     duplicate bitmask claims, or corrupt registers/stack across yields.
   - Mitigation: Every worker claims a unique arrival sequence `1..target` via
     atomic increment, atomically claims its unique bit `cpu_bit_mask(i)` in
     both start and completion bitmasks via CAS loops (failing immediately if
     already set), executes `256` shared atomic increments across two phases
     (`total == target * 256`, `16384` at 64 CPUs), checks a 16-word per-thread
     stack buffer across `Sleep(1)`, and computes a deterministic per-CPU
     32-bit digest independently verified by the main thread. Each `WorkerSlot`
     is padded to 64 bytes (`sizeof(WorkerSlot) == 64`, 64-byte aligned array)
     to prevent false sharing.
10. **Fake SMP, ignored affinity, unstable APIC ID, or duplicate `CPUID` APIC IDs**:
    - An emulator or broken HAL could report `dwNumberOfProcessors > 1` while
      running every thread on CPU 0 or returning identical `CPUID` leaf 1
      Initial APIC IDs (`EBX[31:24]`).
    - Mitigation: Sample `CPUID(1).EBX[31:24]` three times per worker (before
      Phase 1, after `Sleep(1)`, and after Phase 2 + `Sleep(0)`), failing
      closed (`rc=51`) if a pinned worker's APIC ID drifts. Track distinct
      8-bit APIC IDs in a 256-bit bitmap (`smpids`) and, for `target >= 2`,
      require `CPUID` leaf 1 support (`rc=50`) and `smpids == target`
      (`rc=52`).
11. **WOW64 misprobing on 64-bit Windows**:
    - Running a 32-bit PE32 binary (`GXPSMP.EXE`) under WOW64 on XP x64 SP2
      cannot address CPUs `32..63` (including `CPU63`) and sees virtualized
      x86 `GetSystemInfo` metadata.
    - Mitigation: `GXPSMP.EXE` rejects NT `5.2` immediately (`rc=10`), while
      `GXPSMP64.EXE` runs natively as PE32+ AMD64 against full 64-bit
      `KAFFINITY` masks (`0..63`). See [WOW64 vs Native AMD64 Differences](#wow64-vs-native-amd64-differences).
12. **Stale, colliding, uncached, or out-of-range `C:\GXP\NAME.STA` evidence**:
    - `GxpDesktopCheck` accepts each `GXPN5V1 <key>=<0..99>\r\n` marker once
      per boot at byte 0 of a written sector. Overwriting stale files, skipping
      write-through flush, or emitting values `> 99` corrupts or drops evidence.
    - Mitigation: Require `C:\GXP` directory to exist (`rc=12`) and all four
      files (`smpcount.STA`, `smpwork.STA`, `smpids.STA`, `smp.STA`) to be
      absent (`rc=13`) before running. Clamp `smpcount` to `0..99` (all valid
      counts `1..64` and exit codes `0`, `10..64` fit in `0..99`), write each
      file with `CREATE_NEW | FILE_FLAG_WRITE_THROUGH` + `FlushFileBuffers`,
      flush `smpcount`, `smpwork`, and `smpids` first and `smp` last, and fail
      closed (`rc=64`) if any flush fails.

## Build commands

### 32-bit i386 PE32 (`build/GXPSMP.EXE` — Windows 2000 SP4 & Windows XP SP3)

Built from the top-level `Makefile` (`make build/GXPSMP.EXE`):

```sh
i686-w64-mingw32-gcc -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -fno-builtin -nostdlib \
  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
  -o build/GXPSMP.EXE tools/lab/smp.c -lkernel32 -luser32
```

- Pure i386 freestanding PE32 (`subsystem 5.0`, OS version `5.0`, timestamp
  `0`, no `DYNAMIC_BASE`, no `NX_COMPAT`, non-zero `BaseOfData`).
- Imports only Windows 2000 SP4 / XP SP3 exports from `KERNEL32.dll` (31
  imports including `InterlockedIncrement`, `InterlockedExchange`,
  `InterlockedCompareExchange`; zero CRT, zero `libgcc`, zero `USER32`, zero
  `GDI32`, zero `ADVAPI32`).

### 64-bit AMD64 PE32+ (`build/x64/GXPSMP64.EXE` — Windows XP Pro x64 Edition SP2)

Built via [`smp64.mk`](smp64.mk) (`make smp64` once included in `Makefile`, or
standalone `make -f tools/lab/smp64.mk`):

```sh
x86_64-w64-mingw32-gcc -Os -march=x86-64 -mtune=generic -mno-red-zone \
  -Wall -Wextra -Werror -ffreestanding -fno-builtin -nostdlib \
  -Wl,--entry,entry,--subsystem,console:5.2,--major-os-version,5,--minor-os-version,2 \
  -Wl,--no-insert-timestamp,--disable-high-entropy-va,--disable-dynamicbase,--nxcompat \
  -o build/x64/GXPSMP64.EXE tools/lab/smp.c -lkernel32
```

- Baseline AMD64 freestanding PE32+ (`machine 0x8664`, magic `0x020b`,
  `subsystem 5.2`, OS version `5.2`, `ImageBase 0x140000000`, timestamp `0`,
  no `HIGH_ENTROPY_VA`, no `DYNAMIC_BASE`, `NX_COMPAT` set, valid PE checksum,
  valid `.pdata`/`.xdata` Win64 unwind metadata).
- Entry symbol is `entry` (Win64 ABI has no leading underscore).
- Imports only Windows XP Professional x64 SP2 exports from `KERNEL32.dll` (28
  imports; zero CRT, zero `libgcc`, zero `Interlocked*` DLL imports, zero
  `USER32`/`GDI32`/`ADVAPI32`, zero Vista+ APIs).

## Media audit command (32-bit NT 5.0 / 5.1)

```sh
python3 tools/media/nt5_media_audit.py \
  --w2k-iso "$PRIVATE/2000.iso" \
  --xp-iso  "$PRIVATE/xp.iso" \
  --guest   build/GXPSMP.EXE \
  --no-inventory \
  --no-iso-hash \
  --strict-warnings
```

*(Note: `nt5_media_audit.py` audits 32-bit PE32 binaries against Windows 2000
SP4 and Windows XP SP3 x86 media; Windows XP Professional x64 SP2 PE32+ media
auditing requires separate XP x64 media qualification.)*

## WOW64 vs Native AMD64 Differences

Running 32-bit `GXPSMP.EXE` on a 64-bit Windows XP Professional x64 Edition SP2
(NT `5.2` AMD64) guest executes inside the **WOW64** 32-bit emulation layer,
which differs fundamentally from native 64-bit `GXPSMP64.EXE`:

| Behavior | 32-bit `GXPSMP.EXE` on Win2000 / XP x86 (native) | 32-bit `GXPSMP.EXE` under WOW64 on XP x64 SP2 | 64-bit `GXPSMP64.EXE` on XP x64 SP2 (native) |
| --- | --- | --- | --- |
| **PE format / ABI** | PE32 (`0x010B`), `I386`, subsystem `5.0`, `_entry` | PE32 (`0x010B`) translated through `wow64.dll` / `wow64cpu.dll` | PE32+ (`0x020B`), `AMD64`, subsystem `5.2`, `entry`, Win64 ABI |
| **OS gate (`GetVersionExA`)** | Accepts NT `5.0` or `5.1` (`OSVERSIONINFOA`) | Reports NT `5.2` -> **fails closed** with `rc=10` (`RC_BAD_OS`) | Accepts NT `5.2` with `wProductType == VER_NT_WORKSTATION` and `wServicePackMajor >= 2` (`OSVERSIONINFOEXA`) |
| **`GetSystemInfo` arch & CPU count** | `PROCESSOR_ARCHITECTURE_INTEL` (`0`), `1..32` | Virtualizes `PROCESSOR_ARCHITECTURE_INTEL` (`0`) and caps `dwNumberOfProcessors` at `32` (hiding CPUs `32..63`; detecting AMD64 under WOW64 requires `GetNativeSystemInfo` / `IsWow64Process`, neither of which exists on Win2000 SP4) | True `PROCESSOR_ARCHITECTURE_AMD64` (`9`) and full logical processor count `1..64` |
| **Affinity mask width (`DWORD_PTR` / `KAFFINITY`)** | 32-bit (`0x00000001..0xFFFFFFFF`, CPUs `0..31`) | Truncated to 32-bit (`CPUs 0..31` only); even with an XP `5.1` compatibility shim, WOW64 **cannot** represent, query, or pin CPUs `32..63` (including `CPU63`) | Full 64-bit (`0x0000000000000001..0xFFFFFFFFFFFFFFFF`, CPUs `0..63` including `CPU63` = `1ULL << 63`) |
| **`SetThreadAffinityMask` / `GetProcessAffinityMask`** | 32-bit `DWORD_PTR` | 32-bit `DWORD_PTR`; `bit 32..63` unreachable | 64-bit `DWORD_PTR`; pins and re-verifies every CPU `0..target-1` including `CPU63` |
| **Atomic bitmasks & counters** | `KERNEL32!Interlocked*` 32-bit stdcall exports | 32-bit SysWOW64 `KERNEL32!Interlocked*` exports | Inline x86-64 `lock; xaddl`, `xchgl`, and 64-bit `lock; cmpxchgq` (64-bit `KERNEL32.dll` does not export `Interlocked*`) |
| **`CPUID` guard** | 32-bit `pushfl`/`popfl` EFLAGS.ID (bit 21) test before `cpuid` | 32-bit `pushfl`/`popfl` in compatibility mode | `CPUID` is architecturally mandatory in AMD64 long mode; 64-bit `cpuid` with callee-saved `RBX` preserved |
| **Filesystem / registry redirection** | None | `%SystemRoot%\System32` redirects to `SysWOW64` and `HKLM\Software` to `Wow6432Node`; `C:\GXP\` is **not** redirected | None (`%SystemRoot%\System32` is native 64-bit); `C:\GXP\` is the same shared path |

Because `C:\GXP\` is not redirected by WOW64, `GXPSMP.EXE` and `GXPSMP64.EXE`
share the exact same `C:\GXP\smp*.STA` marker path and contract. Never run both
without clearing `C:\GXP\smp*.STA`, and always use native `GXPSMP64.EXE` (never
a compatibility-shimmed 32-bit `GXPSMP.EXE`) to test Windows XP Professional
x64 Edition SP2.

## Command-line interface

```text
GXPSMP.EXE <decimal_count>      (i386:  1..32)
GXPSMP64.EXE <decimal_count>    (AMD64: 1..64)
```

- `<decimal_count>` must be a single base-10 integer in `1..32` (`GXPSMP.EXE`)
  or `1..64` (`GXPSMP64.EXE`) with no leading zero, no sign, and no additional
  arguments or options.
- Any missing, extra, non-decimal, leading-zero, or out-of-range argument fails
  closed with `rc=11`.
- No arbitrary commands, paths, flags, or identifiers are accepted.

## Verification sequence

1. **OS, argument, and `C:\GXP` pre-flight**:
   - Set non-interactive error mode (`SEM_FAILCRITICALERRORS |
     SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX`).
   - Verify OS via `GetVersionExA`:
     - `GXPSMP.EXE`: NT `5.0` (Windows 2000) or NT `5.1` (Windows XP x86).
     - `GXPSMP64.EXE`: NT `5.2` with `wProductType == VER_NT_WORKSTATION` and
       `wServicePackMajor >= 2` (Windows XP Professional x64 Edition SP2).
   - Parse strict `<decimal_count>` in `1..SMP_MAX_CPUS` from
     `GetCommandLineA`.
   - Verify `C:\GXP` exists as a directory and `smpcount.STA`, `smpwork.STA`,
     `smpids.STA`, and `smp.STA` are all absent.
2. **Processor count and full affinity verification**:
   - Call `GetSystemInfo(&si)`, require `wProcessorArchitecture ==
     PROCESSOR_ARCHITECTURE_INTEL` (`GXPSMP.EXE`) or
     `PROCESSOR_ARCHITECTURE_AMD64` (`GXPSMP64.EXE`), record
     `smpcount = min(dwNumberOfProcessors, 99)`, and require
     `dwNumberOfProcessors == target`.
   - Call `GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &sys_mask)`
     and require native-width `sys_mask == expected_mask(target)` (including
     bit 63 / `CPU63` when `target == 64` on AMD64) and `proc_mask == sys_mask`.
3. **Per-processor native thread launch and execution**:
   - Create a private unnamed manual-reset start event.
   - Create `target` native threads with `CreateThread(..., 65536, ...,
     CREATE_SUSPENDED, &tid)` and pin thread `i` to `((smp_mask_t)1u << i)`
     with `SetThreadAffinityMask` while still suspended.
   - Resume all `target` threads and signal the start event.
   - Each worker verifies its own native-width pin via `SetThreadAffinityMask`,
     checks `CPUID` leaf 0/1 and records `EBX[31:24]`, claims a unique arrival
     sequence (atomic increment) and unique start bitmask bit (32-bit or 64-bit
     atomic CAS), executes Phase 1 deterministic math + 128 shared atomic
     increments + 16-word stack check, yields via `Sleep(1)`, re-verifies
     affinity and `CPUID` APIC ID stability, verifies the stack buffer,
     executes Phase 2 deterministic math + 128 shared atomic increments, yields
     via `Sleep(0)`, re-verifies affinity and APIC ID stability, verifies its
     deterministic digest, claims its unique completion bitmask bit, and
     increments the completion counter.
   - Main thread waits with `WaitForMultipleObjects(target, handles, TRUE,
     30000)` (bounded by `MAXIMUM_WAIT_OBJECTS == 64`, failing closed on
     timeout).
4. **Global invariant validation & teardown**:
   - Confirm all `target` workers exited with `WST_OK`, unique thread IDs
     matching `CreateThread`, exact expected masks and digests, exact arrival
     permutation `1..target`, `g_completed_count == target`,
     `g_shared_counter == target * 256`, and `g_unique_mask == g_done_mask ==
     expected_mask(target)`.
   - Count unique 8-bit `CPUID` Initial APIC IDs across all workers (`smpids`).
     For `target >= 2`, require `CPUID` leaf 1 on every worker and
     `smpids == target`.
   - Close all thread and event handles and restore error mode.
5. **Write-through status reporting and numeric stdout**:
   - When `C:\GXP` is present and clean, write four `CREATE_NEW |
     FILE_FLAG_WRITE_THROUGH` + `FlushFileBuffers` status files in order
     (identical marker contract for both 32-bit and 64-bit builds):
     ```text
     C:\GXP\smpcount.STA -> GXPN5V1 smpcount=<0..99>\r\n
     C:\GXP\smpwork.STA  -> GXPN5V1 smpwork=<0..99>\r\n
     C:\GXP\smpids.STA   -> GXPN5V1 smpids=<0..99>\r\n
     C:\GXP\smp.STA      -> GXPN5V1 smp=<0..99>\r\n
     ```
   - Emit numeric-only stdout (`KEY=<u32>\r\n`) and exit with `rc`.

## Safe numeric-only stdout format

Every stdout line uses a static uppercase key and an unsigned decimal integer
value (`KEY=<u32>\r\n`), with zero raw strings, paths, CPU names, or private
identifiers:

```text
RC=0
PASS=1
TARGET=64
SMPCOUNT=64
SMPWORK=64
SMPIDS=64
INTERLOCKED=16384
ELAPSED_MS=42
```

## Deterministic exit codes (`0` and `10..64`)

| `rc` | Symbol | Meaning |
| ---: | --- | --- |
| `0` | `RC_OK` | Full pass: OS, count, full native-width affinity, all `1..32` (`GXPSMP.EXE`) or `1..64` (`GXPSMP64.EXE`, incl. `CPU63`) pinned workers, atomic counters/masks, CPUID APIC stability/uniqueness (`target >= 2`), teardown, and all four `C:\GXP\smp*.STA` flushes succeeded. |
| `10` | `RC_BAD_OS` | Guest OS failed target check (`GXPSMP.EXE`: not NT `5.0`/`5.1`, including WOW64 on NT `5.2`; `GXPSMP64.EXE`: not NT `5.2` Workstation SP2+). |
| `11` | `RC_BAD_ARGS` | Missing, extra, non-decimal, leading-zero, or out-of-range (`< 1` or `> 32` on i386 / `> 64` on AMD64) argument. |
| `12` | `RC_NO_STA_DIR` | `C:\GXP` does not exist or is not a directory. |
| `13` | `RC_STA_EXISTS` | One or more `C:\GXP\smp*.STA` files already existed or could not be confirmed absent. |
| `20` | `RC_BAD_ARCH` | `GetSystemInfo` did not report `PROCESSOR_ARCHITECTURE_INTEL` (`GXPSMP.EXE`) or `PROCESSOR_ARCHITECTURE_AMD64` (`GXPSMP64.EXE`). |
| `21` | `RC_CPU_COUNT_MISMATCH` | `GetSystemInfo.dwNumberOfProcessors != target` (`smpcount` reports actual count, clamped to `99`). |
| `22` | `RC_AFFINITY_QUERY` | `GetProcessAffinityMask` failed. |
| `23` | `RC_SYS_AFFINITY_MISMATCH` | Native-width system affinity mask did not match all `target` bits `0..target-1`. |
| `24` | `RC_PROC_AFFINITY_RESTRICTED` | Process affinity mask did not equal the full system affinity mask. |
| `30` | `RC_EVENT_CREATE` | `CreateEventA` failed for the worker start event. |
| `31` | `RC_THREAD_CREATE` | `CreateThread(..., CREATE_SUSPENDED, ...)` failed. |
| `32` | `RC_THREAD_AFFINITY` | `SetThreadAffinityMask` failed while pinning a suspended worker thread. |
| `33` | `RC_THREAD_RESUME` | `ResumeThread` failed or returned an unexpected suspend count (`!= 1`). |
| `34` | `RC_EVENT_SIGNAL` | `SetEvent` failed while releasing worker threads. |
| `35` | `RC_WAIT_TIMEOUT` | Bounded `30000 ms` timeout expired before all pinned worker threads completed. |
| `36` | `RC_WAIT_FAIL` | `WaitForMultipleObjects` returned an unexpected error. |
| `40` | `RC_WORKER_EXIT` | `GetExitCodeThread` failed or a worker returned an unexpected/aborted status. |
| `41` | `RC_WORKER_AFFINITY_DRIFT` | Worker's `SetThreadAffinityMask(GetCurrentThread(), mask)` did not return `mask`. |
| `42` | `RC_WORKER_BAD_DIGEST` | Worker deterministic digest, stack check, mask slot, or slot index verification failed. |
| `43` | `RC_WORKER_DUP_TID` | Worker thread ID mismatched `CreateThread` or duplicated another worker's ID. |
| `44` | `RC_INTERLOCKED_COUNT` | Atomic arrival set, completion count, or shared counter (`target * 256`) mismatched. |
| `45` | `RC_INTERLOCKED_MASK` | Atomic unique start/done bitmask had a duplicate claim or did not equal `expected_mask(target)`. |
| `50` | `RC_NO_CPUID` | `CPUID` instruction or leaf 1 unavailable on `target >= 2`. |
| `51` | `RC_APIC_DRIFT` | Pinned worker's `CPUID(1).EBX[31:24]` Initial APIC ID changed across yields. |
| `52` | `RC_APIC_NOT_UNIQUE` | Fewer than `target` unique `CPUID` Initial APIC IDs observed on `target >= 2`. |
| `60` | `RC_CLEANUP_FAIL` | Handle cleanup (`CloseHandle`) failed after an otherwise passing run. |
| `64` | `RC_STA_WRITE` | Failed to create (`CREATE_NEW`), write, or flush one of the four `C:\GXP\smp*.STA` files. |

## Scope and limitations

- **Single processor group / 64-CPU ceiling**: Windows XP Professional x64
  Edition SP2 (NT `5.2`) uses a single 64-bit `KAFFINITY` group (`<= 64`
  logical processors, `MAXIMUM_WAIT_OBJECTS == 64`, legacy 8-bit xAPIC IDs in
  `CPUID(1).EBX[31:24]`). Processor counts `> 64`, Windows 7+ processor
  groups, and x2APIC IDs `>= 256` are outside NT `5.2` and unsupported.
- **Separate NT 5.2 qualification**: Per [`../../AGENTS.md`](../../AGENTS.md),
  NT `5.2` / Windows XP x64 SP2 requires its own media, loader, firmware, and
  live guest qualification; `GXPSMP64.EXE` cross-build and ABI inspection do
  not substitute for live execution on an XP x64 SP2 guest or for Windows
  2000 SP4 / XP x86 SP3 testing.
- [Lab staging and verification](../../docs/smp.md) cover the i386 MPS
  and AMD64 ACPI paths. Use the original HAL for XP x64 and provide an
  MP conversion receipt only for i386.
