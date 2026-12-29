# Offline NT 5 bring-up

Use the [XP x64 procedure](../../docs/xp64.md) for the primary XP guest.
The common i386 package below covers Windows 2000 and the XP SP3 regression
image. The [SMP procedure](../../docs/smp.md) links the two workflows and
specifies which boot image, HAL and evidence to use for each guest.
For XP x64 on the J516c use [sustained load and gaming](../../docs/smp.md#sustained-load-and-gaming)
to exercise the native scheduler, Win32 clients and Apple GPU in one offline boot.

## Failure modes and evidence

Before running anything, take a clean powered-off checkpoint. Use a disposable disk with no external networking, shared folders or physical disks. Keep an unmodified VGA recovery copy. Never boot an unattended installer against a real disk.

Expect wrong-architecture binaries, missing imports, old service registrations, missing HAL exports, disks with stale PnP entries, unsupported chip IDs, stalled counters, duplicate scroll events, missing network bindings, and a software renderer reporting success on its own. A successful compiler exit or a desktop screenshot cannot rule these out. Verify the archive and media separately. Preserve failed runs.

1. Build the common package once. Verify the archive SHA-256, extract it privately, and compare the manifest against all extracted files before use. Keep the identical bytes for both guest runs.
2. First use an ordinary emulated PC with an IDE disk, 512 MiB RAM and networking disabled. On each guest run `GXPBUS`, `GXPPNP`, and `GXPCTL probe` as a local administrator from the extracted directory. Keep stdout and exit status. On a normal PC the driver must refuse to start and the service and file must be removed. An import error, permission error, hang or bugcheck is a failure. Run the probe again to check cleanup.
3. On a verified J516c use the volatile offline build with storage disabled. Run the same inventory and probe. Require the correct chip, board and capabilities. Use `GXPCTL start` for a longer session, `GXPCTL status` for a second handle, and close all clients before `GXPCTL stop`. Repeat after a cold boot. Stop on any firmware, thermal or DMA fault.
4. Run the individual driver exercises. Record battery and fan telemetry across a sample change, actual input gestures, PnP state, DHCP on an isolated adapter and renderer readback. Run stock and opt-in graphics in different folders. A network scan or link alone does not prove IP traffic. A pass on a software renderer does not prove AGX.
5. Keep a private evidence directory per guest with source revisions plus working-tree digest, firmware profile and SHA-256, archive SHA-256, OS build and service pack, architecture, host machine, storage state, commands, observed results and sanitized diagnostic reports. Keep private logs out of Git.

The read-only inventory is suitable for other models. The bridge and firmware are for supervised experiments only. Use the Windows service control tool from an administrator-owned folder or read-only CD. Keep the matching GXP.SYS beside it until cleanup finishes.

## Pre-OS disk and firmware check

Before sending installed media, create a sparse, disposable 3072 MiB raw disk
with `python3 tools/lab/romcheck.py "$PRIVATE/probe"`. The destination must
be new. Run with the offline firmware. Never write the sector to another disk.
The boot sector requires a valid BIOS extended read of the **last** sector, so
signed 32-bit offset truncation, wrong size and an incorrect drive number can
be detected before attempting NT startup. It checks the ROM banner and identity
record with its checksum. It only uses BIOS disk reads and a serial console.
The final record prints the feature mask in hexadecimal. This is a firmware
check, not an exercise of any NT driver or its advertised capabilities.
An ordinary PC must reach the disk check and print `[GXP] ROM absent`.

### Repeatable command file

From the extracted GXP directory run `SMOKE.CMD generic` on the emulated PC. On the supervised offline J516c run `SMOKE.CMD j516c` instead. Extract the optional graphics archive beside the baseline one to include app-local render checks. A fresh RUN.TXT under the guest's temporary directory contains a marker and individual return value for each attempted stage. Keep the entire report private until reviewed. END only means collection finished. Check the probe status, release, actual returned pixels and absence of failures. Zero from stock rendering alone can indicate software. An unavailable driver is only expected on the generic PC. This script does not associate with Wi-Fi, install a video miniport or change DPI.

On an ordinary PC the expected pair is `probe=3` and `repeat=3`, with a missing-device error and `cleanup=complete` for each attempt. A generic startup failure or an unremoved service does not satisfy the negative control. On the J516c require `probe=0`, successful feature-specific results and `stop=0`.

## Preparing the Standard PC boot copy

QEMU can install the MPS uniprocessor HAL even with ACPI off and one CPU.
On J516c the XP SP3 MPS HAL halted during early initialization because the
MP table was absent. Preserve the original HAL and use the Standard PC HAL
from that installation disc as a per-boot override in the test copy.

The staging tool is deliberately narrow. A live disk, mislabeled edition,
unexpected layout, stale guest folder, existing HAL override, unsupported
BOOT.INI or incomplete archive could produce a misleading or unsafe run.
Use a **powered-off**, read-only 3072 MiB regular image with one active FAT32
partition starting at LBA 63 and the English WINNT system directory. Verify
the matching disc with [the media audit](../../docs/media.md). Install
mtools, xorriso and 7-Zip on the build host. The output must be new and
private. It contains an entire licensed guest. Keep the output outside Git.

```sh
python3.12 -B tools/lab/stage.py xp "$PRIVATE/clean.raw" "$PRIVATE/xp.iso" \
    "$PRIVATE/xp-test" --graphics
```

Use `2000` for Windows 2000 SP4. The tool compares both archives with the
local build, reads back every copied file and the loader entry, and produces
a private receipt. It never edits the source disk. By default, run the
command file above by hand. Avoid copying the original test machine's
answer files or profiles to another system.

For an unattended, disposable, offline guest with a private COM1 log, add
`--smoke generic` for the ordinary PC refusal test or `--smoke j516c` for
the supervised Apple hardware test. This places a launcher in the English
All Users Startup folder of the copy. It runs at the first desktop logon
with the privileges of that user. Use a lab administrator. The launcher
keeps the full output in `C:\GXP\LAB.TXT` and sends only `[NTLAB]` status
lines to COM1 as each check finishes. Serial output uses fixed test names
and exit codes, without forwarding command output. It skips subsequent logons if the report exists. A START
without END, an ABORT, a missing COM port or a missing report is incomplete
evidence. Check each status inside the report, including device results.

## Early bridge exercise

Desktop Plug and Play can consume the entire thermal test window. A Windows
kernel boot alone does not prove the client can open the bridge. The lab
build must reject a generic PC before any debug output, keep the ordinary
driver and archives unchanged, and never modify an installed system. Test
the read-only SMC and input snapshots separately. A stale pixel, a swapped
color, a comparator device, a missing chip check, a partial IOCTL and a
failed close must all prevent a graphics pass. Check firmware power-off
and fan release independently. A successful kernel test still leaves the
Win32 clients and desktop presentation to verify.

On a fresh, powered-off checkpoint, use the procedure below with libhivex
installed. The normal archive and the inventory package exclude this image.
Keep the test disk outside Git. Only boot it through the offline, volatile
J516c firmware or as a negative control in an isolated lab VM.

```sh
make -C drivers/bridge early PYTHON=python3.12
python3.12 -B tools/lab/stage.py xp "$PRIVATE/clean.raw" "$PRIVATE/xp.iso" \
    "$PRIVATE/xp-early" --early
```

The tool adds the noncritical system-start service `GXPLAB` to the first
control set in the **copy**. It requires both Current and Default to select
that set. Use a separate copy for the desktop smoke run. Never install both
drivers together. Discard this copy after testing. The lab entry calls the
same bridge objects as `GXP.SYS`. After successful firmware identification,
the reinitialization callback opens the device as SYSTEM and issues buffered
requests. It checks the offline capability mask, reads SMC and trackpad
records and tests a 64 by 64 surface with a clear, a solid triangle, interior
and exterior pixels and a close. Only fixed ASCII status lines go to the
AuroraCsm debug console. Require `[GXPEARLY] driver=loaded`, `offline=verified`,
`power=sample`, `input=sample`, `adapter=T6031`, `triangle=pass` and `end`.
Neither a missing line nor silent refusal on a generic PC is positive evidence.

For a comparison run, save a private JSON mapping of the actual files
served to their SHA-256 digests before boot. Include the keys `winxp.hdd`
and `winxp.iso` or the two corresponding `win2k` names. Use the raw serial
and controller logs from one boot and a new output path.

```sh
python3.12 -B tools/lab/verify_early.py \
    "$RUN/guest-serial.bin" "$RUN/console.log" \
    "$PRIVATE/xp-early/receipt.json" "$RUN/inputs.json" "$RUN/early-result.json"
```

The verifier requires firmware admission, a retired GPU submission, all
4,096 pixels matching the reference, 2,016 changed pixels, kernel
pixel checks and clean power-down. It checks fan release after a logged
wake. A completed command alone can describe an empty draw. Keep the
staging receipt, controller logs and input manifest on the private host.

## Isolated PCnet check

Use a disposable copy with the inbox PCnet driver already bound. On a new
device, wait for Plug and Play to finish and restart the copy if necessary.
Registry enumeration alone may report a device with a configuration problem.
A bound adapter may have a self-assigned address or a stale lease. Verify a
fresh lease, guest-side status and a reply in each direction.

In a private, short-path directory, start a QEMU guest with a single network
attachment. Omit any other network options, shared folders or monitor ports.

```sh
-netdev stream,id=lab,server=on,addr.type=unix,addr.path="$PRIVATE/lan.sock" \
-device pcnet,netdev=lab
```

Start the peer once the socket exists. It only connects to the specified
Unix socket, never configures an interface and never forwards traffic.
It serves one machine using the TEST-NET-1 documentation subnet.

```sh
python3.12 tools/lab/offline_net.py "$PRIVATE/lan.sock" "$PRIVATE/lan.json"
```

From a guest prompt run the following commands. Keep output inside the lab.

```bat
GXPNET.EXE /target:pcnet
ping -n 2 192.0.2.1
```

Require a live, configured PCnet device, an active DHCP lease, a successful
probe and both replies. Shut down the guest, close its QEMU session and
retain the peer's JSON receipt alongside the guest results. The receipt
counts replies sent. Verify the received count inside Windows. This check
does not exercise Wi-Fi, AGX or AuroraCsm's PCnet implementation.

## Supervised J516c radio check

Keep automated tests on the isolated peer. The following check needs a
trusted operator, a direct boot cable and permission to use the selected
network. The J516c's own radio handles association. PCnet carries Ethernet
between Windows and firmware. Keep both Windows guests off the general LAN.

1. Follow the [firmware build](../../docs/firmware.md) with a fresh desktop
   composition. Replace `--offline --offline-pcnet` with
   `--allow-live-radio --lab-join`. Use `--jit --jit-user --jit-x87 --game-render`
   for user translation. Require all five ANS settings off and board
   identity before and after chainload. Pin the exact FD independently.
   Each build has its own private radio package containing fresh entropy.
2. Stage a private clean boot disk with `--lease-check` in place of
   `--smoke`. The logon command checks PCnet readiness once. It never
   selects a network or reads a profile. Preinstall any pending PnP devices
   offline, shut down, and hash the copy used for the run.
3. For an approved network, build the [local macOS helper](profile.c) from
   the repository root. GlassXP uses its own login Keychain item,
   `org.aurora-silicon.glassxp.wifi`. A profile from another project is
   never selected automatically. Use a private directory and two owner-only
   regular input files containing the exact bytes with no trailing newline.
   Remove the temporary inputs after provisioning. Use `check` to check
   availability or `forget` to remove the item.

   ```sh
   umask 077
   clang -Os -Wall -Wextra -Werror -Wno-deprecated-declarations tools/lab/profile.c \
     -framework Security -framework CoreFoundation -o "$PRIVATE/keychain"
   chmod 700 "$PRIVATE/keychain"
   "$PRIVATE/keychain" add "$SSID_INPUT_FILE" "$PASSPHRASE_INPUT_FILE"
   "$PRIVATE/keychain" check
   ```

   Never use password arguments, environment variables, answer files or guest storage.
   The host sends a reusable network key through the cable in RAM. Control
   physical access to both machines. The cable provides no remote attestation.
4. Place the Mu build manifest in `$RUN/manifest.json`, the composition
   manifest in `$RUN/overlay.json`, and the validated Aura profile in
   `$RUN/profile.json`. Use an absolute, private run directory. The profile
   name must be `j516c-win2k-volatile` or `j516c-winxp-volatile`. Turn off
   the inbox, USB debugging and tracing. The serve directory must contain
   only the read-only edition HDD and ISO, `tpmtfw-j516c.bin`, the matching
   `j516wifi.bin` and an 80-byte zero-filled `g9join.buf`. Verify SHA-256
   against the staged inputs and save the filename-to-digest mapping in
   `inputs.json`. Save validation output in `validate.json` and the
   post-chainload identity in `identity-after.log`.
5. In the supervised launcher, substitute the following for the usual
   boot command. Keep the temperature, power, DMA and cleanup supervisor
   active. Set `PYTHONPATH` to
   the pinned Aura proxyclient. Only the local pinned [transfer helper](join_transfer.py) is
   accepted. Keep the original inputs private.

```sh
"$PYTHON" -B -u tools/lab/boot_join.py "$PRIVATE/keychain" "$FD_SHA256" \
  "$PYTHONPATH/tools/boot_windows.py" --profile "$RUN/profile.json" \
  --device "$AURADEVICE" --guest-serial-device "${AURADEVICE%1}3" \
  --out "$RUN/boot" boot
```

Wait for a counter sample after the ACK before requesting exit. Firmware
reports changed counts at most once every 15 seconds. Stop immediately on
a safety fault regardless of the current sample.

After supervised exit verify SMC close, fan release if acquired, AGX
power-off, no radio DMA faults and return to the same proxy. Save the
supervisor booleans `off`, `closed` and `unconfirmed` in `release.json`.
If present, `serial_sha256` must cover the serial stream through the
supervisor's shutdown sample. Firmware may append reset messages later.
End `session.log` with the verified return identity. Keep all raw logs
private. Check the completed run with the following command.

```sh
python3.12 -B tools/lab/verify_join.py "$RUN" "$PRIVATE/lease-result.json"
```

The verifier separates a preboot link, Windows DHCP traffic, an ACK for
the adapter, a blocked outgoing IPv4 frame using the offered address and
the logon probe. It retains partial results and exits unsuccessfully on
missing evidence. The lab filter drops ordinary traffic and never reports
packet contents, network names, keys or addresses. A successful check
does not establish internet access or Windows picker behavior.

### Check the live picker on the already associated network

Use the same supervised process and a known local profile. Add
`--picker-check` to the fresh firmware build and use the following
private disk and verification commands for each edition.

```sh
python3.12 -B tools/lab/stage.py "$EDITION" "$PREPARED" "$DISC" "$STAGE" \
  --refresh --picker-check
# Boot and supervise as above. Wait for all five numeric outcomes.
python3.12 -B tools/lab/verify_join.py "$RUN" "$PRIVATE/picker-result.json" \
  --picker-stage "$STAGE/receipt.json"
```

Windows starts the bridge, runs the tray exercise, checks the lease
and stops the bridge. Lab firmware allows guest status and scan commands
only. It rejects guest join and disconnect requests even if an application
tries to bypass the picker. The verifier requires status and a nonempty
list after Windows starts, a successful application result, an address
in Windows, a matching DHCP exchange and confirmed shutdown. It rejects
an attempt to change the connection. A preboot scan alone cannot pass.
The only guest disk results accepted here are fixed numeric codes for
`wifistart`, `picker`, `lease`, `wifistop` and `wifiend`. Do not run a
desktop workload in this profile.

## Offline Win32 graphics and panel check

Use only a trusted, private, disposable Standard PC image with offline PnP
complete. Keep a separate, unmodified checkpoint. Use the same verified
EXEs, SYS and application-local DLLs for both versions of Windows.
The following example uses an XP checkpoint previously prepared with this
tool. Substitute `2000` and the corresponding files for SP4.

```sh
make verify PYTHON=python3.12
python3.12 -B tools/lab/stage.py xp "$PREPARED" "$DISC" "$STAGE" \
  --refresh --desktop-check --before-shell
```

- `--refresh` accepts a previous Standard PC boot entry and verifies the
  existing HAL against the edition's disc. Use a clean copy without a
  previous launcher, service or report. Omit this option for first staging.
- `--desktop-check` includes the graphics package and runs the fixed
  `SMOKE.CMD j516c trace` command. It exercises brightness and attempts to
  restore the initial setting. Avoid simultaneous brightness input. By
  default the command runs from the All Users Startup folder after logon.
- `--before-shell` selects a one-shot interactive LocalSystem service on
  NT 5 instead of Startup. Its only command runs the checked script in
  `C:\GXP`. Never boot this test copy on a network, allow other users or
  untrusted files on it, or reuse it for ordinary sessions. Discard the
  entire disk after the run. A service result cannot prove Explorer logon.

Compose fresh J516c desktop firmware with `--offline --offline-pcnet
--game-render --compare --jit --jit-user --jit-x87 --desktop-check`.
Suppress all five ANS settings, uploads and capture. Use the normal
supervised boot and exit with power and thermal monitoring. Set up the
same private folder layout as the radio procedure, keeping only the
HDD, ISO and trackpad firmware in the serve directory. No radio package
or profile is used. Keep the composition receipt in `overlay.json`.

Before diagnosing an interactive boot, distinguish a service that never
started, a locked desktop, an absent shell, a blocking dialog, a missing
taskbar, a Startup script that never ran and a failed app launch. A working
service on WinSta0 is insufficient evidence of a usable desktop. Only test
on disposable offline disks. Never send keystrokes, record titles or change
the login policy to get past a prompt.

Use `--desktop-check --observe-shell --refresh` on an offline checkpoint
prepared with the opt-in display miniport. The observer runs as a service
and has no command launcher. Only the normal All Users Startup entry runs
the lab tools as the signed-in user. This option is mutually exclusive with
`--before-shell`. Samples at 10, 30, 60 and 120 guest seconds stop once
Explorer and the taskbar are visible with no detected dialog. Some samples
can arrive after Startup. A sample is diagnostic, never proof of a pass.

| Code | Meaning |
| --- | --- |
| 0 | Default desktop active, shell and visible taskbar present |
| 1 or 2–19 | Unclassified or known visible dialog with shell present |
| 20–39 | Startup dialog category, such as hardware or system |
| 40–59 | Default desktop without a ready shell, plus the dialog code |
| 60–89 | Recognized system startup dialog on the Winlogon desktop |
| 90–92 | Input desktop unavailable, another desktop, or an unidentified startup dialog |
| 93–94 | No caption available or startup progress dialog |
| 95–99 | Application, system, entry point, DLL initialization or media error |

The [observer](desktop.c) checks only top-level windows against fixed
classes and captions. It reads no controls, records no text and changes
no input state. The user session must produce its own successful shell
marker. The picker check exercises the tray with the radio off. The mode
check must change resolution, exercise GDI and restore the original mode.
On a fresh image, installing the opt-in VBE miniport through Device Manager
is a separate step. Preserve inbox VGA and confirm the new binding on a
second boot. Never infer driver binding from the PCI ID alone.

For the [GLQuake check](game.md), use the same offline firmware settings
and add `--compare-groups`. This enables ordered AGX batches and checks
their output against the scalar reference. Retain the per-draw build for
the individual API exercise. Use a fresh private stage directory.

```sh
python3.12 -B tools/lab/stage.py xp "$PREPARED" "$DISC" "$STAGE" \
  --refresh --desktop-check --observe-shell --benchmark \
  --glquake "$LOCAL_EXE" "$LOCAL_PAK0" --demo 2
```

The game and benchmark are independently optional. The demo number
selects one of the three recordings on the verified local media.
The default is 1. The benchmark draws a separate 320×240 OpenGL scene.
Use the [timing profile](../../docs/firmware.md#timing-and-scanout-on-the-j516c)
for the paired clock and worker checks. Compare `benchmark.clear_interval_ms`
across the first and last clear. The outer interval bracketed by
`fpsbegin` and `fpsend` includes file overhead. Keep both rates separate from game frame rates
and DCP scanout. A successful timing result requires 30 measured frames,
visible transfers, readback and at least 30 matched GPU submissions
between the timing markers. Later game draws cannot satisfy this check.
Use `benchmark.frame_fps` to exclude the file markers. The [timing
procedure](bench.md) requires 30 ordered firmware samples in this mode.

Add `--gestures` only with an operator at the machine. At
`touchready=0`, move the built-in trackpad, perform a secondary click,
scroll with two fingers and press Tab. The observer waits up to 90
seconds and reports flags for those four events. No input is synthesized.
An unattended run omits this switch and cannot certify physical input.

Staging verifies both known input hashes and copies just those files and
the two local renderer libraries. The launcher requires demo and level
evidence plus at least three subsequent window presentations. The game
never runs from the pre-shell service. No game content enters either ZIP.

The offline firmware recognizes an allowlist of numeric test results at
the start of volatile disk writes. NT caches writes, so allow a final
flush before exit. There is no dependency on a working COM1 binding.
The optional NT5 service must run on the Windows interactive station to
exercise a window-backed context. Verify the host result after shutdown.

```sh
python3.12 -B tools/lab/verify_desktop.py "$RUN" "$STAGE/receipt.json" "$RESULT"
```

Inspect each exit code in the result. An ordinary PC should stop at
`probe=3` with driver cleanup complete. The J516c must start the bridge,
report DCP feedback for both brightness changes, complete the GPU smoke
clients and return each readback result. The separate GL, DirectDraw and
Direct3D 7, 8 and 9 HAL runs each require acceleration. The verifier joins GPU
submission, state, retirement and comparison records by sequence number.
It requires both triangles of the keyed 32×32 sprite and both triangles of
the stretched 48×48 strip. It rejects a partial run even if the guest
writes the END marker. In the service and observer workflows the final
Direct3D 7, 8 and 9 success markers use synchronous writes. This lets
the verifier isolate matching 128×128 draws for each later API before
the next check begins. The display cadence measures panel refresh only.

The comparison firmware traces the first 4,096 draws. The verifier checks
that sequence numbers start at 1 and have no gaps. When
`draw_trace_limit_reached` is true, the counts cover the recorded prefix
of the run. Do not infer a game frame rate or a total draw count. A game
pass also needs gameplay evidence, at least three subsequent visible
presentations, a clean exit and an idle GPU bridge.
In grouped mode `compared_draws` and `isolated_draws` count matched
submissions. Each submission may contain many triangles. The verifier
checks the TA record before attributing two sprite triangles to one job.

The later Direct3D checks return 12 on a pixel mismatch, 30 for the
wrong DLL location, 31 for a local load failure, 32 for a caught exception,
33 for a missing HAL, 34 for failed readback, 35 for texture setup, 36
for scene boundaries, and 37 or 38 for individual draw failures.

For diagnostics, `ddframe=24` means the source color key could not be set,
`25` means the keyed copy failed, and `26` means the stretched copy failed.
`ddframe=12` indicates a pixel mismatch. The [smoke script](SMOKE.CMD)
keeps the report in the guest and sends only the stage and numeric result.
It checks the isolated PCnet lease last to allow time for the DHCP client
to start. This test never exercises the radio. Keep raw logs private.
