# NT 5.0 / NT 5.1 Display Failure Modes and Test Plan

Before implementing the GlassXP display utility (`GXPDISP.EXE`), the opt-in
bounded Bochs VBE display miniport (`gxpvbe.sys`), or `gxpvbe.inf`, this
document lists every concrete failure mode that must be prevented and tested
across **Windows 2000 Pro SP4 x86 (NT 5.0.2195)** and **Windows XP Pro SP3 x86
(NT 5.1.2600)** on AuroraCsm.

## Verified AuroraCsm / Glass9x Display ABI (Read-Only Reference)

From `mu/Silicon/Apple/AppleSiliconPkg/Application/AuroraCsm/`
(`AuroraCsmDevices.c`, `AuroraCsmMachine.h`, `AuroraCsmMmu.c`,
`AuroraCsmCore.c`, `AuroraCsmUefiHost.c`, `roms/csm_vgabios.asm`) and
`Glass9x/drivers/display/` (`README.md`, `panel/`):

- PCI `00:02.0`: `PCI\VEN_1234&DEV_1111&SUBSYS_11001AF4&REV_02`, PCI class
  `03/00/00` (VGA-compatible controller), Type 0 header, no IRQ.
- BAR0 (`0x10`): 32-bit prefetchable MMIO at `0xE0000000` (`CSM_GPA_LFB_BASE`).
  - Baseline AuroraCsm aperture: `16 MiB` (`0x01000000`).
  - J516c native panel firmware overlay aperture: `32 MiB` (`0x02000000`).
- Bochs VBE Dispi I/O ports `0x01CE` (index) / `0x01CF` (data), 16-bit I/O:
  - Reg `0` (`ID`): `0xB0C5` (read-only).
  - Reg `1..3`: `XRES`, `YRES`, `BPP`.
  - Reg `4` (`ENABLE`): `0x0000` disables BGA (returns to legacy VGA);
    `0x0041` (`ENABLED | LFB_ENABLED`) or `0x00C1` (`+ NOCLEAR`) enables LFB.
  - Reg `5..9`: `BANK`, `VIRT_WIDTH`, `VIRT_HEIGHT`, `X_OFFSET`, `Y_OFFSET`.
  - Reg `10` (`VIDEO_MEMORY_64K`): read-only `CSM_GPA_LFB_SIZE / 65536`
    (`256` = 16 MiB, `512` = 32 MiB).
- Host presentation constraints:
  - 32-bpp XRGB8888 with `X_OFFSET == 0 && Y_OFFSET == 0` uses the zero-copy
    fast path directly from `M->Vram` whenever `VirtW * H * 4 <= LFB_SIZE`.
  - 16-bpp RGB565 converts through `M->Vga.RenderBuf`, capped at
    `<= 1920 * 1080` pixels (and possibly smaller if scratch is tight); larger
    16-bpp modes are silently dropped by `CsmVgaPresentIfDirty`.
  - `UefiPresentFb` `ScaleXEnd` / `SrcPackScratch` cap source width at `4096`.
  - ARM64 firmware exclusively owns Apple DCP, DART, RTKit, panel brightness
    (Fn+F1/F2), and 120 Hz swap cadence. Guest x86 must never access DCP MMIO.

---

## Failure Modes

### A. Shared NT 5.0 (Win2K SP4) / NT 5.1 (WinXP SP3) Loader and Binary Failures

| ID | Failure mode | Concrete consequence | Prevention & test |
| --- | --- | --- | --- |
| F01 | Post-Win2K static import in `gxpvbe.sys` (e.g. `VideoPortGetVersion`, `VideoPortQueryServices`, `VideoPortAllocatePool`, `VideoPortCreateEvent`, `VideoPortCreateSpinLock`) or any import from `ntoskrnl.exe` / `hal.dll` | Win2K SP4 `MmLoadSystemImage` fails with `STATUS_ENTRYPOINT_NOT_FOUND` | Restrict `gxpvbe.sys` imports strictly to Win2K+XP `videoprt.sys` baseline exports; enforce allowlist in `verify_display.py` |
| F02 | `VIDEO_HW_INITIALIZATION_DATA.HwInitDataSize` passed only as `SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA` | Win2K SP4 `VideoPortInitialize` rejects with `STATUS_REVISION_MISMATCH` (`0xC0000059`) | Try `SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA` and fall back to `SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA` on `STATUS_REVISION_MISMATCH`; test both in host E2E harness |
| F03 | Missing `.reloc` base relocation table, `IMAGE_FILE_DLL` set, or zero/invalid PE `CheckSum` on `gxpvbe.sys` | Win2K/XP kernel loader rejects driver (`STATUS_IMAGE_CHECKSUM_MISMATCH` `0xC0000221`) or crashes during relocation | Link with `--subsystem,native:5.0 --enable-reloc-section --disable-dynamicbase --disable-nxcompat`; patch & verify exact PE checksum in build pipeline |
| F04 | Post-Win2K static import or CRT DLL dependency (`msvcrt.dll`, `RegGetValueA`, `AttachConsole`, `GetTickCount64`) in `GXPDISP.EXE` | Fails to start on clean Win2K SP4 x86 | Zero-CRT `-nostdlib` PE32 console subsystem 5.0 importing only Win2K+XP exports from `KERNEL32`, `USER32`, `GDI32`, `ADVAPI32`; enforce allowlist in `verify_display.py` |
| F05 | Non-i386/i486 instructions (SSE, MMX, `cmov`, `rdtsc`, `cpuid`, `ud2`, `sysenter`) emitted by GCC | Illegal instruction fault on strict x86 emulation profiles | Compile with `-march=i386 -mno-sse -mno-mmx`; scan `objdump -d` in `verify_display.py` |

### B. Bounded Hardware Probe, Aperture & Mode-Set Safety Failures

| ID | Failure mode | Concrete consequence | Prevention & test |
| --- | --- | --- | --- |
| F06 | Hardcoding `0xE0000000` or touching BGA I/O ports `0x01CE`/`0x01CF` before verifying PCI identity | Corrupted unrelated hardware or wrong MMIO writes if bound to non-Bochs adapter or relocated BAR0 | Read PCI config via `VideoPortGetBusData` first; require `VID=0x1234`, `DID=0x1111`, `BaseClass=0x03`, `SubClass=0x00`, Type 0, and PnP-assigned BAR0 from `VideoPortGetAccessRanges` matching BAR0 before touching any I/O port |
| F07 | Unverified or conflicting BGA I/O port access `0x01CE-0x01CF` | Port conflict with another device or unchecked raw port I/O | Declare `0x01CE` len `2` in `HwLegacyResourceList`; verify presence in PnP access ranges or call `VideoPortVerifyAccessRanges` before `VideoPortGetDeviceBase` |
| F08 | Aperture overrun: exposing `3456x2234x32` (30,882,816 B) on a 16 MiB aperture, trusting BAR0 alone or `BGA[10]` alone, or 32-bit integer overflow in `W * H * Bpp/8` | Guest writes past `CSM_GPA_LFB_SIZE` (dropped writes / corrupted screen / unmapped GPA) | Cross-check both PnP BAR0 length and `BGA[10] * 65536`; clamp `VerifiedAperture = min(Bar0Len, BgaMemBytes)` with sane upper cap; filter all modes using 64-bit byte math; test 16 MiB, 32 MiB, and mismatched BAR0/BGA[10] cases |
| F09 | Large 16-bpp mode exceeding AuroraCsm `RenderBuf` capacity | Silent black screen because `CsmVgaPresentIfDirty` drops frames when `W*H > RenderCapPixels` | Restrict 16-bpp RGB565 modes to `<= 1280x1024`; expose high resolutions exclusively as 32-bpp XRGB8888 (`XOff=0`, `YOff=0`, zero-copy fast path) |
| F10 | BGA register programming without disable-first, non-zero offset/bank, or unverified readback | Torn scanout, wrong stride, or silent hardware rejection | Always write `ENABLE=0`, then `XRES/YRES/BPP/VIRT_W/VIRT_H/XOFF=0/YOFF=0/BANK=0`, then `ENABLE=0x41` (`|0x80` if `NO_ZERO_MEMORY`), and read back `XRES/YRES/BPP/ENABLE` to confirm |
| F11 | `VideoPortMapMemory` failing when `VIDEO_MEMORY_SPACE_P6CACHE` is unsupported on Win2K / emulated CPU | Mode switch fails with black screen or fallback to 640x480x16 | Try `VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_P6CACHE`, and on failure retry plain `VIDEO_MEMORY_SPACE_MEMORY`; cap mapping to verified aperture; test retry path in host E2E harness |
| F12 | Device stuck in BGA LFB mode on bugcheck, shutdown, reboot, or Safe Mode | Unreadable BSOD / reboot text screen or broken Safe Mode recovery | `HwResetHw` disables BGA (`ENABLE=0`) and returns `FALSE` so HAL invokes `INT 10h` Mode `03h`; `IOCTL_VIDEO_RESET_DEVICE` disables BGA and invokes `VideoPortInt10(0x0003)`; `gxpvbe` is never added to `SafeBoot` keys |
| F13 | Leaking `BgaPortBase` when `HwFindAdapter` rejects invalid hardware | Kernel I/O mapping leak on failed probe | Free `BgaPortBase` via `VideoPortFreeDeviceBase` on every error exit after mapping; verify zero leaks in host E2E harness |
| F14 | False mode pruning via static 1024x768 EDID on 32 MiB J516c panel | Windows hides `1728x1117x32` and `3456x2234x32` in Display Properties | Return `VIDEO_ENUM_NO_MORE_DEVICES` from `HwGetVideoChildDescriptor` so Win2K/XP binds Default Monitor without pruning aperture-verified modes |
| F15 | Guest x86 attempting direct access to Apple DCP / DART / RTKit MMIO | Undefined behavior / security violation | Strictly absent from both miniport and utility; guest uses Bochs BGA + LFB only |
| F16 | Undersized or malformed VRP input/output buffers or out-of-range `ModeIndex` | Kernel out-of-bounds read/write BSOD | Validate exact buffer sizes and `modeIdx < NumModes` on every `HwStartIO` IOCTL before dereferencing; test malformed IOCTLs in host E2E harness |

### C. INF & Inbox Driver Preservation Failures

| ID | Failure mode | Concrete consequence | Prevention & test |
| --- | --- | --- | --- |
| F17 | Overwriting or replacing inbox `vga.sys`, `vgasave.sys`, `framebuf.dll`, or `display.inf` | Destroys guaranteed inbox Safe Mode / VGA recovery path | Opt-in `gxpvbe.inf` copies only `gxpvbe.sys` to `%12%` and references existing inbox `framebuf` (`InstalledDisplayDrivers = framebuf`); verified by `verify_display.py` |
| F18 | Using `,NTx86`-only `[Manufacturer]` decoration in `gxpvbe.inf` | Windows 2000 Pro SP4 fails to match any hardware IDs | Use undecorated `[Manufacturer]` model section compatible with both Win2K SP4 and WinXP SP3; verified by `verify_display.py` |
| F19 | Matching generic `PCI\CC_0300` in `gxpvbe.inf` | Unintended takeover of non-Bochs display adapters | Match only `PCI\VEN_1234&DEV_1111&SUBSYS_11001AF4&REV_02` and `PCI\VEN_1234&DEV_1111` |
| F20 | Wrong service parameters (`StartType != 3`, `ErrorControl != 0`, or non-CRLF / non-ASCII INF) | SetupAPI parse error or boot hang on display driver failure | Enforce `StartType = 3`, `ErrorControl = 0`, `LoadOrderGroup = Video`, `VgaCompatible = 0`, ASCII + CRLF in `verify_display.py` |

### D. Display Utility (`GXPDISP.EXE`) Mode Testing, Safe Mode, DPI & Restore Failures

| ID | Failure mode | Concrete consequence | Prevention & test |
| --- | --- | --- | --- |
| F21 | Writing untested display mode to registry before user confirmation | Unusable / out-of-range desktop that persists across reboots | Always run `CDS_TEST` first, apply temporary non-persistent mode (`flags = 0`), run bounded countdown confirmation, and auto-revert on timeout/cancel/error; persist (`CDS_UPDATEREGISTRY`) only with explicit `/persist` AND interactive confirmation |
| F22 | Failing to restore prior `DEVMODEA` when test fails, times out, or runs non-interactively | Leaves desktop stranded in temporary resolution | Snapshot `ENUM_CURRENT_SETTINGS` before any change; treat non-interactive stdin or timeout as revert; verify GDI dimensions return to saved mode; test in host E2E harness |
| F23 | Running mode switches or DPI changes in Safe Mode unintentionally | Unexpected display mutation during recovery boot | Detect `GetSystemMetrics(SM_CLEANBOOT) != 0`; refuse mutating commands unless user explicitly passes `/allow-safemode`; test both refused and opt-in paths |
| F24 | Corrupting NT5 DPI settings without reversible backup, or overwriting original backup on second `dpi set` | User cannot restore original 96 DPI / font metrics | Restrict DPI to `{96, 120, 144, 192}`; save one-time atomic backup in `HKCU\Software\GlassXP\Display\DpiBackup` (including original value presence flags plus raw `NONCLIENTMETRICSA`/`ICONMETRICSA`) before first write; verify readback before mutating live keys |
| F25 | Partial DPI registry write when user lacks HKLM Administrator privileges | `HKCU` updated while `HKLM` untouched (inconsistent NT5 DPI) | Pre-check write access or roll back any written key on error so zero partial state remains; test rollback in host E2E harness |
| F26 | `dpi restore` leaving newly created values behind when they were originally absent | Dirty registry after restore | Track `present` bit per key in backup; delete values that did not exist before `dpi set`, and restore exact saved `NONCLIENTMETRICSA`/`ICONMETRICSA`; test in host E2E harness |
| F27 | Failing to translate `EnumDisplayDevicesA` `DeviceKey` (`\Registry\Machine\...`) on Win2K/XP | Utility cannot read live `gxpvbe.sys` telemetry or `InstalledDisplayDrivers` | Normalize `\Registry\Machine\` prefix (case-insensitive) to `HKEY_LOCAL_MACHINE`; verify in host E2E harness |
| F28 | Unsanitized host/PII strings or truncated output buffer in report files | Privacy leak or silently corrupted E2E artifact | Emit strictly allow-listed classifications and numeric fields; detect buffer overflow and return error exit code `2` |
| F29 | WinXP `VideoPortGetAccessRanges` sets `VIDEO_MEMORY_SPACE_P6CACHE` (`0x08`) or `DENSE` (`0x04`) in `RangeInIoSpace` for prefetchable BAR0 (`0xE0000008`), causing `!ranges[i].RangeInIoSpace` to misclassify BAR0 as I/O | `gxpvbe.sys` works on Win2K SP4 but fails `HwFindAdapter` with `ERROR_DEV_NOT_EXIST` on WinXP SP3 | Test `(ranges[i].RangeInIoSpace & VIDEO_MEMORY_SPACE_IO) == 0u`; cover prefetchable `P6CACHE` BAR0 in `test_e2e_miniport.c` |
| F30 | Calling `VideoPortVerifyAccessRanges` with only `bgaReq` (1 range) drops BAR0 from claimed ranges, or passing `Slot=NULL` / small `ranges[8]` fails on multi-range PCI VGA | `VideoPortGetAccessRanges` or `VideoPortMapMemory` fails on XP/2K when PnP omits legacy BGA I/O or exposes >8 descriptors | Use 16-entry `ranges`, pass `&pciSlot`, and pass `{bar0Range, bgaReq}` (2 ranges) to `VideoPortVerifyAccessRanges`; test in `test_e2e_miniport.c` |
| F31 | Missing `DefaultSettings.*` in `gxpvbe.inf` leaves fresh Win2K/WinXP installs in 4-bpp VGA fallback | After installing `gxpvbe.inf`, Windows stays at 4 bpp until manually switched | Add device-local `HKR,, DefaultSettings.*` (`800x600x32@60`) to `[GxpVbe_SoftwareDeviceSettings]` and verify in `verify_display.py` |
| F32 | GDI pixel probe assuming exact 8-bit RGB round-trip on 16-bpp RGB565 modes or failing to verify transition from original pixel | False failure on 16-bpp modes or false pass when pixel already equaled probe color | Use RGB565-safe saturated probes guaranteed distinct from `before`, require exact match on 24/32 bpp and quantized match on 16 bpp, and restore `before` |
| F33 | Unconditionally setting `DM_DISPLAYFREQUENCY` when restoring a `savedDm` with `dmDisplayFrequency <= 1` (e.g. XP `vgasave`) | `ChangeDisplaySettingsExA` restore returns `DISP_CHANGE_BADMODE`, leaving desktop stranded | Set `DM_DISPLAYFREQUENCY` only when `> 1`; on restore failure retry without `DM_DISPLAYFREQUENCY` and then `NULL` registry fallback |
| F34 | `GXPDISP.EXE exercise` choosing <=8 bpp, >1920x1200, over-aperture, or wrong preference order instead of `1728x1117x32` / highest <= `1920x1200` favoring 32 bpp | Wrong resolution tested or `CDS_TEST` failure aborts when a lower supported mode works | Rank candidates by `(bpp DESC, 1728x1117 pref, area DESC, width DESC, 60Hz pref)` and test in order via `CDS_TEST`; cover in `test_e2e_disp.c` |
| F35 | `GXPDISP.EXE exercise` blocking on stdin, persisting to registry (`CDS_UPDATEREGISTRY`), failing to hold 3s for firmware VBE sampling, or leaving desktop un-restored on error | Lab hang, unwanted persistent mode change, missed VBE sample, or unreadable error code | Never read stdin, never call `CDS_UPDATEREGISTRY`, assert `ENUM_REGISTRY_SETTINGS` unchanged, hold 3000ms with post-hold check, always revert on error, return distinct numeric codes `1-90` |
| F36 | `IOCTL_VIDEO_MAP_VIDEO_MEMORY` returning `NO_ERROR` with `P6CACHE` but `mapLen < reqLen` or `virtAddr == NULL` without falling back to plain `VIDEO_MEMORY_SPACE_MEMORY` | Mode switch fails unnecessarily when `P6CACHE` map is truncated | Unmap partial `P6CACHE` mapping and retry plain `VIDEO_MEMORY_SPACE_MEMORY` before returning error |

---

## Verification & E2E Test Strategy

1. **Cross-build + Binary/INF Verification (`make verify`)**:
   - Cross-compile `../../build/GXPDISP.EXE` and `../../build/display/gxpvbe.sys` with `i686-w64-mingw32-gcc`, copy `gxpvbe.inf` to `../../build/display/gxpvbe.inf`, patch the exact NT5 PE checksum on `gxpvbe.sys`.
   - Run `verify_display.py` to validate PE headers, `.reloc` presence, PE checksum, Win2K+XP import allowlists, i386/i486 disassembly cleanliness, and INF invariants.
2. **Host End-to-End Emulation Harnesses (against unmodified `gxpvbe.c` and `gxpdisp.c`)**:
   - `test_e2e_miniport.c`: exercises the real `gxpvbe.c` miniport across Win2K SP4 (W2K fallback + P6CACHE retry + 16 MiB aperture), WinXP SP3 (32 MiB J516c aperture + `3456x2234x32`), mismatched BAR0/BGA[10] clamping, bad PCI ID / missing BGA / port conflict refusal with leak check, power off/on restore, malformed VRP rejection, and `HwResetHw` VGA fallback.
   - `test_e2e_disp.c`: exercises the real `gxpdisp.c` utility across `status`, `modes`, `driver`, Safe Mode refusal + `/allow-safemode`, live mode test with timeout auto-revert, interactive confirmation + `/persist`, `dpi set` + `/metrics` + repeated set (preserving original backup) + `dpi restore` (including deleting originally absent values), and HKLM access-denied rollback.
   - Produce a repeatable, sanitized JSON verification artifact at `../../build/display/verify-report.json` distinguishing cross-build, host emulation, and unverified on-device guest status.
3. **On-Device Guest Verification (Windows 2000 Pro SP4 x86 and Windows XP Pro SP3 x86)**:
   - Document exact manual steps on disposable guest disk copies with untouched inbox recovery paths (not executed in this build-host session).
