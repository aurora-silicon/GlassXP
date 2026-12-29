# Multiprocessor testing on J516c

AuroraCsm executes x86 or AMD64 instructions on Apple silicon. The guest
CPU count controls NT affinity masks and APIC IDs. It does not add physical
cores to the Mac. Measure elapsed time separately before recommending a
processor count for performance.

| Guest | Test ceiling | Boot path |
| --- | ---: | --- |
| Windows 2000 Professional SP4 | 2 | i386 MPS HAL and MP kernel |
| XP Professional x64 Edition SP2 | 64 | Native AMD64 ACPI HAL, two virtual packages of 32 cores |
| XP Professional SP3 regression | 32 | i386 MPS HAL and PAE MP kernel, two virtual packages of 16 cores |

Start with **two virtual processors**. On the 16-core J516c, the default SMP
firmware runs a boot processor and up to three secondary workers.
The 32- and 64-processor profiles deliberately share those four physical
cores to test the boundaries of NT affinity masks. They are stress tests.
Ordinary builds without `--smp` retain the single-processor path.

Windows 2000 Professional has a
[two-processor limit](https://news.microsoft.com/source/1999/08/17/microsoft-announces-final-packaging-for-windows-2000/).
XP distinguishes [processor packages and cores](https://devblogs.microsoft.com/oldnewthing/20061002-00/?p=29513).
The lab exercises one native affinity mask with one thread per virtual core.
Verify actual scheduling for each edition and topology.

## Disk and firmware

Use private, read-only input media and powered-off checkpoints. Each output
directory must be new. For XP x64, follow [the AMD64 steps](xp64.md).
For Windows 2000, run the following from the repository root.

```sh
umask 077
make package desktop-check PYTHON=python3.12
python3.12 -B tools/lab/stage.py 2000 "$PRIVATE/clean.raw" \
  "$PRIVATE/2000.iso" "$PRIVATE/probe" --smp-probe 2
python3.12 -B tools/lab/smp_stage.py 2000 "$PRIVATE/probe/win2k.hdd" \
  "$PRIVATE/mp" --iso "$PRIVATE/2000.iso"
```

For i386 XP use `xp`, `xp.iso` and `winxp.hdd`.
The [MP staging tool](../tools/lab/smp_stage.md) preserves the original
loader entry. Windows 2000 uniprocessor setup can remove interlocked
instruction prefixes. The tool restores the matching SP4 components from
the service pack on the copy to prevent a UP/MP image mismatch.

Record whether the checkpoint has stock VGA or the optional
[GXPVBE miniport](../drivers/display/README.md). For a powered-off
Standard PC image already prepared by the lab, use `stage.py --refresh`
on the checkpoint before converting its copy to MPS. The refresh updates
the tools on the copy. It does not replace an installed display driver.
Record the hash of the driver actually in the guest.

Follow [firmware preparation](firmware.md) with a fresh desktop profile,
the corresponding guest prefix and the following flags, here for XP x64.

```sh
--guest winxp64 --profile desktop --offline \
  --disk-mib 3072 --ram-mib 512 --compare --compare-groups \
  --game-render --desktop-check --smp 2
```

For CPU-only testing, leave the network adapter out. To reproduce the
i386 runs, add `--offline-pcnet`. The XP x64 SP2 disc has an inbox match
for the 82540EM presented by `--offline-e1000`. All three XP x64 stress
boots showed a Found New Hardware Wizard, including the run with no
adapter. The shell probe only identifies the window. It cannot tell
which device opened it.
Both adapters connect only to the firmware's in-memory test server.
The CPU probe does not check the network driver or a DHCP lease.

For a ceiling test, change **both** `--smp-probe` and `--smp` to the
count in the table. Keep each disk paired with its matching firmware.
Without `--physical-cores`, the interpreter keeps the boot processor (BSP)
and schedules additional CPUs across available Apple workers.
It prefers performance cores and caps the total at four after eight- and
16-worker runs reached the thermal stop. Above two guest CPUs the firmware
reserves a minimum 2 ms cooling interval between work slices. The BSP owns
device service and cooling. On i386 MPS stress runs with more than four
virtual CPUs, a worker can switch to its next virtual CPU early when
the current one executes `PAUSE` after its first 32 instructions.
The instruction retires and normal interrupt and timer checks still run.
Leave the thermal guard active. Require every worker to park and confirm
fan release on exit. Do not combine this profile with JIT, scanout workers,
the UP clock adjustment, live radio or physical storage.

## Physical cores on XP x64

The opt-in J516c profile maps each guest processor to a distinct Apple
core. Build the [fixed-work benchmark](../tools/lab/corebench.md), then
stage independent copies of the same XP x64 ACPI checkpoint. Match the
processor count on both sides. For example, use these options for 16.

| Step | Additional arguments |
| --- | --- |
| Disk staging | `--smp-probe 16 --core-bench` |
| Firmware preparation | `--smp 16 --physical-cores` |

Use the offline desktop flags above, replacing `--smp 2` with the chosen
firmware arguments. Leave both test NICs disabled for a comparison with
the [J516c measurements](j516c.md#xp-x64-on-physical-cores).

The 4, 8 and 12 processor profiles select performance cores. The 16
processor profile adds the four efficiency cores. The firmware looks up
the boot processor in Aura's live CPU metadata before filtering secondary
cores for availability. The boot processor handles device service on a
performance core. In the 16-core profile, APIC IDs 1–4 run on efficiency
cores and 5–15 run on performance cores. Earlier stress tests showed the
highest processor IDs in each virtual package doing much of the work.
Each AP owns one guest context until shutdown. XP sees ordinary AMD64
processors and makes its own thread placement decisions.

At most once per 500 microseconds, the boot core publishes a new sequence
number, worker mask and duration and wakes the secondary cores. Each
measures its own elapsed time. The interpreter and shared device timers use
the physical counter. Virtual counter offsets can differ across cores.
The secondary cores can all execute together. Each gets a minimum share of
one core's time. Workers that reached user mode or ran 128 instructions in
a burst share the remaining allowance. With 15 busy workers and a budget
of three, each gets 100 microseconds per window. The interpreter checks
the deadline every 64 instructions and discards missed windows. Halted
cores wait for events, then check interrupts and local timers. The boot
core handles device I/O and the existing whole-machine cooling interval.

The initial allowance is two. Valid temperature and fan telemetry permits
three below 80 °C. With both fans at 4,500 RPM or more it rises to four
below 77 °C and five below 74 °C. It drops to two at 80 °C and one at
85 °C. Missing data or a stopped fan also limits it to one. This controls
execution time. It leaves the online processor count unchanged.

Use the same benchmark binary, source image, RAM and adapter settings for
all runs. Keep the session open until the final `workrc` marker. Firmware
timestamps measure the interval between the two workload markers. The
verifier checks the launcher, executable and per-core evidence, including
the boot core, unique worker identities, instructions and parking. Timing
is reported only for successful, complete workloads. The largest number
of secondary workers inside overlapping interpreter bursts is recorded
as `core_mapping.peak_concurrent_aps`. It excludes the boot processor and
does not measure sustained CPU utilization.

## Sustained load and gaming

The extended XP x64 run checks several failure modes that a short affinity
test can miss. A worker may stop retiring instructions, the fans may stop
responding, a Win32 client may load the wrong DLL, or a later draw may
appear to pass on the strength of an earlier GPU submission.

Build the [native CPU probe](../tools/lab/corebench.md) and Win32 graphics
package. Use local, verified GLQuake shareware media, which stays outside
the repository. Give each processor count a fresh destination.

```sh
umask 077
make xp64 desktop-check graphics-package PYTHON=python3.12
make -f tools/lab/corebench.mk verify PYTHON=python3.12
python3.12 -B tools/lab/stage.py xp64 "$CHECKPOINT" "$ISO" "$DEST" \
  --smp-probe 12 --sustain --glquake "$GLQUAKE" "$PAK0" --demo 2
```

Prepare the matching offline firmware with `--smp 12 --physical-cores`
using the desktop flags above. For all cores use 16 in both commands.
Keep the thermal guard and storage isolation active throughout the run.
Use `--sustain` by itself for a CPU-only trial or omit it to isolate the
graphics exercise. The CPU-only completion marker is `loadrc`. When a game
is staged, wait for `end` and check each preceding result independently.

For a separate affinity comparison, restage a fresh copy with
`--game-bsp`. This selects guest CPU 0 for the GLQuake launcher and its
child only. The launcher verifies the process mask and APIC ID and
checks the child's inherited mask. Keep the same firmware, processor
count, demo, startup deadline and completion checks. Record both runs,
including any timeout. The verifier records `game_bsp` when requested.

The native observer checks the shell. Windows then runs the pinned probe
and the optional CPU workload. The [gaming script](../tools/lab/x64play.cmd)
starts the AMD64 kernel bridge. Win32 clients exercise Direct3D 7, 8 and 9,
the [OpenGL benchmark](../tools/lab/bench.md) and [GLQuake](../tools/lab/game.md)
under WOW64. The script stops the bridge after the last test.

In this physical XP x64 profile, `--compare-groups` enables
[ordered graphics transfers](https://github.com/aurora-silicon/mu/blob/f868b59b1eaf0139c66b9bb896fa5cf1a0cae5de/Tools/LegacyCsm/nt/nt_play.py). The boot core
handles GPU commands, including those forwarded by secondary cores.
Workers can read status and move sequential payloads under the device
lock. The AMD64 fast path checks I/O permission, transfer bounds and
page access before copying. Transfers that cannot use this path fall
back to ordinary emulated I/O. The final stream counters record group
enables and the number of words copied in each direction.

Use the verifier below with the run directory and `$DEST/receipt.json`.
The `sustained` section covers the interval between the CPU workload
markers. The `gaming` section separates GPU command and comparison
evidence by phase. Frame rates refer to 29 intervals between 30 clears
in the 320×240 OpenGL scene. These runs use the interpreter and reference
comparisons.

For GLQuake, firmware stamps the script transition out of the OpenGL
benchmark, the verified level entry and the first three subsequent
presentations. The start interval includes script and launcher overhead.
All five `GXPPLAY` marks must be ordered and unique. The two intervals
between presentations must each contain new, partially covered 320×240
draws matched by the GPU comparison. This rules out startup-only draws
followed by window repaints. The intervals include synchronization and
marker writes and cannot establish a sustained game frame rate.
The `render_call_ns` totals measure only the firmware render calls and
their barriers. Reference comparison and presentation happen outside them. See the
[J516c results](j516c.md#sustained-load-and-gaming).

## Evidence

Serve only the matching HDD, ISO and required firmware sidecar. Keep the
transfer inbox closed. The [native probe](../tools/lab/smp.md) runs after
Explorer starts. Require `shell=0`, exactly the requested count in each
of `smpcount`, `smpwork` and `smpids`, and `smp=0`. CPU startup alone
cannot verify thread affinity or forward progress. Retain the original
artifacts even on failure.

After returning the target to proxy mode, reduce the private run directory.
It must contain the build manifest, overlay manifest as `overlay.json`,
launch profile, validation and input hashes, `serve/`, `boot/`, the session
log and cooling release record.

For a manual stop, keep the final proxy identity in `session.log`. An
automated gaming run can close after the guest reports success for the game,
stop and end stages. Its `release.json` must contain `reason` set to
`desktop complete` and the SHA-256 of the final serial log. Retain the original
file times for the release record, `vdm.log`, `ready.log` and `identity.log`,
in that order. The verifier checks the guest exit, shutdown order, GPU power,
fan release and proxy return. A timeout fails even if the proxy recovered.

```sh
python3.12 -B tools/lab/verify_smp.py "$RUN" "$PRIVATE/probe/receipt.json" \
  --mp-receipt "$PRIVATE/mp/receipt.json" "$PRIVATE/windows2000-result.json"
python3.12 -B tools/lab/verify_smp.py "$RUN64" "$PRIVATE/x64-run/receipt.json" \
  "$PRIVATE/xp64-result.json"
```

The result includes hashes, per-CPU instruction counts, guest probe
markers, physical worker count, parking and cooling state. Check
`scheduling_passed` and `desktop_clear` separately. A dialog at startup
can leave the scheduling result valid while failing the full run. When
using `--core-bench`, also require `benchmark_passed` and a positive
`elapsed_ns`. Compare only passing runs with the same `corebench_sha256`.
If the disk requested the [Win32 comparison](xp64.md#check-a-win32-program-on-xp-x64),
that must pass too. The result covers only the exercises selected for this boot.
