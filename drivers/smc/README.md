# Windows 2000 SP4 + XP SP3 SMC Telemetry Tool (`GXPSMC.EXE`)

Shared NT 5 x86 read-only battery, thermal and fan telemetry tray monitor, CLI utility and privacy-safe guest report generator for **Windows 2000 SP4 (NT 5.0, build 2195)** and **Windows XP SP3 (NT 5.1, build 2600)** running under AuroraCsm on Apple silicon.

`GXPSMC.EXE` reads the 32-byte `G9SM` telemetry block exclusively through the GlassXP kernel driver (`\\.\GlassXP`) using `CreateFileA(GXP_PATH, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)` and `DeviceIoControl(..., GXP_IOCTL_SMC, NULL, 0, raw, 32, &returned, NULL)` with symbols imported from [`../../include/gxp.h`](../../include/gxp.h).

## Firmware ownership and safety boundaries

- **Read-only access only**: opens `\\.\GlassXP` strictly with `GENERIC_READ`, sends zero input bytes to `GXP_IOCTL_SMC`, and closes the device handle immediately after each poll so the kernel driver can be stopped, updated or uninstalled cleanly while the tray monitor is running.
- **Firmware owns cooling**: `GXPSMC.EXE` never writes SMC keys, never overrides fan targets, never modifies thermal limits or workload throttling, never plays audio, never forces shutdown, never vetoes `WM_POWERBROADCAST`, and never fakes sleep. Displayed temperature bands are informational guest-side thresholds derived from read-only SoC temperature samples.
- **Zero Ring-3 hardware access**: contains zero x86 `in`/`out`/`ins`/`outs` port I/O instructions and zero direct BIOS physical address reads (`0x000FD000` / `0x000FE000` / `0x000E0000`). The kernel driver owns physical memory access and central seqlock validation.
- **Zero CRT and Windows 2000 SP4 ABI floor**: single i486-compatible PE32 executable (`OSVersion 5.0`, `SubsystemVersion 5.0`, `Windows CUI`, `-nostdlib`), statically importing only Windows 2000-present ANSI exports from `KERNEL32.dll`, `USER32.dll`, `GDI32.dll` and `SHELL32.dll` (never importing XP-only `AttachConsole` or Vista+ APIs).
- **Hardware-agnostic**: never hardcodes a specific Mac board label or dual-fan assumption; every sensor, battery and fan display is gated strictly by the live `G9SM` validity mask.

## Failure modes (documented before implementation)

1. **Unsupported OS (non-NT5 / Win9x / NT 4.0)**: `GetVersionExA` reports `dwPlatformId != VER_PLATFORM_WIN32_NT` or `dwMajorVersion < 5`. Refuses device I/O before calling `CreateFileA`, performs zero raw memory reads, reports `os_supported=no` / `UNSUPPORTED_OS`, and exits with code `10`.
2. **Kernel driver absent or stopped**: `CreateFileA(GXP_PATH, ...)` fails with `ERROR_FILE_NOT_FOUND` or `ERROR_PATH_NOT_FOUND`. Reports `UNAVAILABLE: Driver not found` (`DRIVER_UNAVAILABLE`, exit `3`), suppresses all telemetry rows to `Unavailable`, falls back to read-only Win32 `GetSystemPowerStatus` for battery visibility only, and retries opening on subsequent polls so starting the driver later recovers automatically.
3. **Device open access denied or I/O error**: `CreateFileA` fails with `ERROR_ACCESS_DENIED` or another Win32 error. Fails closed (`UNAVAILABLE: Access denied` / `UNAVAILABLE: Device open failed`, exit `3`), never retries with `GENERIC_WRITE`, and records only the numeric Win32 status code.
4. **IOCTL transport failure or wrong output length**: `DeviceIoControl(GXP_IOCTL_SMC, NULL, 0, raw, 32, &returned, NULL)` returns `FALSE` or `returned != 32`. Zero-initialized output buffer is discarded, tracking resets, handle closes immediately, and CLI/report exits with code `4` (`IOCTL_ERROR`).
5. **Header or schema mismatch**: Bytes `0..3` are not ASCII `G9SM` (`0x4D533947`), `version != 1`, `size != 32`, undefined validity bits `10..15` are non-zero (`(valid & 0xFC00) != 0`), or reserved bytes `28..31` are non-zero. Snapshot is rejected (`No signature`, `Bad version`, `Bad size`, `Bad valid mask`, `Nonzero reserved`), all rows clear to `Unavailable`, and CLI/report exits with code `5` (`INVALID_RECORD`).
6. **Uninitialized or torn/unstable seqlock**: `sequence == 0` (`Sequence is zero`) or odd `sequence` (`(seq & 1) != 0`). Even though the kernel driver checks the seqlock centrally, user mode defends in depth by retrying up to 8 times on odd `seq` and rejecting persistent odd/zero sequences (`Snapshot unstable` / `Sequence is zero`, exit `5`). Transient `ST_UNSTABLE` preserves any previously latched high-temperature band as `Held (no sensor)` rather than clearing an active thermal warning.
7. **No valid telemetry fields (`valid == 0`)**: Header and even sequence are valid, but no validity bits `0..9` are set (e.g., upstream Aura SMC transport failure). Never reports `LIVE`; shows `UNAVAILABLE: No valid fields` (or retains held thermal band), and exits with code `5` (`INVALID_RECORD`).
8. **Out-of-range field value**: Any field whose validity bit is set falls outside its accepted range (`battery > 100`, `external_power > 1`, `charging > 1`, `fan_policy > 2`, `soc_temp < -40.0 C` or `> 150.0 C`, `batt_temp < -40.0 C` or `> 100.0 C`, `fan_rpm > 20000`, `fan_max == 0` or `> 20000`). The raw out-of-range value is suppressed and replaced with `Invalid`, the status escalates to `RANGE ERROR`, and CLI/report exits with code `6` (`RANGE_ERROR`).
9. **Unconfirmed initial or post-resume sample**: Before a second distinct even sequence number is observed (at startup or immediately after a power-resume broadcast), the tool never claims `LIVE`; it reports `WAITING: Initial sample` / `WAITING: Resumed sample`. Paired back-to-back resume events (`PBT_APMRESUMEAUTOMATIC` + `PBT_APMRESUMESUSPEND`) do not reset the 10-second staleness grace clock a second time.
10. **Stale / frozen provider and 32-bit tick rollover**: Valid block whose `sequence` does not change for `>= 10000 ms` (or does not advance across multi-poll `--report` / `--cli --polls N` checks). Uses unsigned 32-bit wrap-safe `GetTickCount()` subtraction, latches `STALE` once reached so a 49.7-day tick wrap never clears staleness, tags valid rows `[STALE]`, retains held high-temperature warnings, and exits with code `7` (`STALE`).
11. **Sequence wraparound**: `0xFFFFFFFE -> 0x00000002` (firmware skips `0`). Checked with `seq != last_seq` so wraparound counts as valid advancement rather than false staleness.
12. **Partial telemetry across diverse Macs**: Desktop Macs without a battery (`B_BATT` unset) or fanless Macs without fans (`B_F0`/`B_F1`/`B_F0M`/`B_F1M` unset) report `LIVE (PARTIAL)` / `PASS_PARTIAL` (exit `0` when present fields are valid, in range and advancing). Absent fields stay `Unavailable`, and the hot zero-RPM fan warning triggers only when at least one reported fan tachometer is valid and every reported fan reads `0 RPM` at high temperature — never falsely alarming on fanless Macs.
13. **Thermal band hysteresis and loss of SoC sensor**: Flags High at `>= 85.0 C` and Very High at `>= 95.0 C`, holding through the `80.1..84.9 C` hysteresis band down to `<= 80.0 C`, and retaining `Held` across stale/unstable/missing SoC readings. Clearly labeled as a guest display band while firmware retains sole cooling ownership.
14. **Battery alerts and AC-charging deficit drain**: Flags Low at `<= 15%` and Critical at `<= 5%` on battery, when external power is absent/not charging, or when battery percentage drops despite `external_power=1` and `charging=1` (under-powered adapter deficit). Never uses modal popups, audio or forced shutdown.
15. **Tray, window, Explorer restart and shutdown lifecycle**: Uses the 64-byte `szTip` `NOTIFYICONDATAA` V1 structure (`cbSize = 88`) guaranteed on both Windows 2000 SP4 and XP SP3, re-registers on `TaskbarCreated`, enforces single GUI/tray instance via `FindWindowA` without blocking concurrent `--cli` / `--watch` / `--report` invocations, detaches the console via `FreeConsole()` in GUI/tray mode while preserving synchronous console stdout/stderr/exit-codes on Windows 2000 SP4 in CLI/report mode, handles `WM_QUERYENDSESSION`/`WM_ENDSESSION` for clean shutdown, and allows closing `--tray` mode cleanly if the taskbar is absent.
16. **Privacy leaks in guest reports**: Reports strictly emit fixed ASCII keys, bounded numbers and fixed enum tokens. Never emits computer name, username, domain, SID, volume label/serial, MAC address, SSID, machine serial/MLB/ECID, `szCSDVersion` free text, raw pointers, physical addresses, environment variables, or the local `--report` output file path.
17. **Invalid CLI arguments or report write failures**: Unknown flags, conflicting modes, duplicate `--report`, out-of-range `--polls` (`1..10000` for CLI/watch, `1..32` for `--report`) or `--interval` (`500..60000` ms), or overlong `--report` paths (`>= 260` bytes) fail closed with exit `2` (`USAGE_ERROR`) and zero side effects. Report file creation/write/flush failures close handles and exit with code `8` (`WRITE_ERROR`).
18. **NT5 binary and ABI regressions**: Verified mechanically via PE32 header audit, Windows 2000 SP4 export allowlist, i486-only / zero-port-I/O / zero-hardcoded-BIOS-address disassembly check, and deterministic rebuild SHA-256 comparison.

## `G9SM` Wire ABI (32 bytes, little-endian, read via `GXP_IOCTL_SMC`)

The NT bridge validates the firmware record before returning it to the guest.

| Offset | Type | Valid bit | Field | Accepted range |
| --- | --- | --- | --- | --- |
| `0` | `u32` | — | Magic | ASCII `G9SM` (`0x4D533947` LE) |
| `4` | `u8` | — | Version | `1` |
| `5` | `u8` | — | Size | `32` |
| `6` | `u16` | — | Validity mask | Bits `0..9` (`0x03FF`); bits `10..15` must be `0` |
| `8` | `u32` | — | Sequence | Non-zero and even when stable (`seq != 0 && (seq & 1) == 0`) |
| `12` | `u8` | `0x0001` | Battery percent | `0..100` |
| `13` | `u8` | `0x0002` | External power | `0` (No) or `1` (Yes) |
| `14` | `u8` | `0x0004` | Charging | `0` (No) or `1` (Yes) |
| `15` | `u8` | `0x0008` | Fan policy | `0`=Unknown, `1`=Automatic, `2`=Boost |
| `16` | `i16` | `0x0010` | SoC temperature | `-400..1500` deci-°C (`-40.0..150.0 C`) |
| `18` | `i16` | `0x0020` | Battery temperature | `-400..1000` deci-°C (`-40.0..100.0 C`) |
| `20` | `u16` | `0x0040` | Fan 0 RPM | `0..20000` |
| `22` | `u16` | `0x0080` | Fan 1 RPM | `0..20000` |
| `24` | `u16` | `0x0100` | Fan 0 max RPM | `1..20000` |
| `26` | `u16` | `0x0200` | Fan 1 max RPM | `1..20000` |
| `28` | `u32` | — | Reserved | Must be `0` |

## Usage

```bat
GXPSMC.EXE                              Start GUI monitor + system tray icon (default)
GXPSMC.EXE --gui                        Start GUI monitor + system tray icon
GXPSMC.EXE --tray                       Start minimized in the system tray
GXPSMC.EXE --fallback-tray              Only show tray icon when Win32 reports no battery
GXPSMC.EXE --cli [--polls N] [--interval MS]
                                        Print read-only telemetry to stdout (default 1 poll)
GXPSMC.EXE --watch [--polls N] [--interval MS]
                                        Live CLI polling (default 2000 ms; Ctrl+C to stop)
GXPSMC.EXE --report [PATH|-] [--polls N] [--interval MS]
                                        Emit privacy-safe guest report (default 3 polls @ 2000 ms)
GXPSMC.EXE --version                    Print tool version
GXPSMC.EXE --help                       Show help
```

Slash (`/cli`, `/tray`, `/report:PATH`, `/?`) and hyphen (`--cli`, `--report=PATH`) flag styles are both supported.

### Exit codes (CLI / Watch / Report)

| Code | Meaning |
| --- | --- |
| `0` | Valid telemetry (`PASS` / `PASS_PARTIAL` / `--help` / `--version`) |
| `2` | Invalid CLI usage (`USAGE_ERROR`) |
| `3` | `\\.\GlassXP` driver unavailable or access denied (`DRIVER_UNAVAILABLE`) |
| `4` | `GXP_IOCTL_SMC` failed or returned `!= 32` bytes (`IOCTL_ERROR`) |
| `5` | Invalid `G9SM` header, zero/unstable seqlock, or no valid fields (`INVALID_RECORD`) |
| `6` | One or more valid fields out of range (`RANGE_ERROR`) |
| `7` | Sequence did not advance or stayed unchanged `>= 10s` (`STALE`) |
| `8` | Output or report file write failed (`WRITE_ERROR`) |
| `10` | Unsupported OS (non-NT5 host) (`UNSUPPORTED_OS`) |

## Build, audit and E2E verification

```sh
make -C drivers/smc all verify
make -C drivers/smc e2e
```

To save a repeatable JSON verification artifact to a private scratch path outside Git:

```sh
make -C drivers/smc e2e REPORT=/tmp/gxpsmc-e2e-report.json
```

To build into a custom output path without modifying `../../build/`:

```sh
make -C drivers/smc OUT=/tmp/GXPSMC.EXE all verify
```

## Repeatable guest replay per target OS

Use disposable disk copies with internal Mac physical storage inaccessible and an AuroraCsm build exposing `G9SM` telemetry together with the GlassXP kernel driver (`\\.\GlassXP`). Record the GlassXP commit, firmware revision, machine/board, exact OS build and Service Pack, guest architecture, and `shasum -a 256 build/GXPSMC.EXE`.

- **Windows 2000 SP4 (`5.0.2195`, x86)**:
  1. Confirm `\\.\GlassXP` kernel driver is loaded cleanly and reboot once before testing.
  2. Run `GXPSMC.EXE --cli --polls 2` from `cmd.exe`; confirm `os_target=win2000_sp4`, advancing `seq`, valid fields, and `%ERRORLEVEL% == 0`.
  3. Run `GXPSMC.EXE --report C:\GXP\SMCREP.TXT`; inspect `SMCREP.TXT` for `summary.result=PASS` (or `PASS_PARTIAL` on desktop/fanless hardware) and confirm zero local paths, hostnames, usernames or machine identifiers appear.
  4. Launch `start "" GXPSMC.EXE --tray`; confirm tray icon appears in the Windows 2000 taskbar with telemetry tooltip, left-click opens the monitor window, right-click `Exit` removes the tray icon, and Windows 2000 logs off / shuts down cleanly while open.
- **Windows XP SP3 (`5.1.2600`, x86)**:
  1. Repeat the identical commands (`GXPSMC.EXE --cli --polls 2`, `GXPSMC.EXE --report C:\GXP\SMCREP.TXT`, `start "" GXPSMC.EXE --tray`) using the exact same `GXPSMC.EXE` binary hash.
  2. Confirm `os_target=winxp_sp3`, Explorer-restart tray recovery (`TaskbarCreated`), concurrent CLI/report invocation while the tray monitor is active, and clean `WM_ENDSESSION` shutdown.

## Qualification status

- **Cross-build (`i686-w64-mingw32-gcc`)**: Verified by `make -C drivers/smc verify` (PE32 i386, OS/Subsystem `5.0`, Windows 2000 SP4 import allowlist, zero CRT, zero port I/O, zero direct BIOS address references, deterministic SHA-256 rebuild).
- **Host E2E simulation**: Verified by `make -C drivers/smc e2e` against `gxpsmc.c` + `../../include/gxp.h` across Windows 2000 SP4 and Windows XP SP3 scenarios (IOCTL contract, schema/seqlock/range/staleness/rollover, thermal bands, battery alerts, tray lifecycle, CLI errors, and privacy-leak checks).
- See the [J516c record](../../docs/j516c.md) for firmware cooling and kernel sample results. Verify battery alerts, tray operation and repeated sampling on each desktop separately.
