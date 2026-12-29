# GlassXP NT 5.0 / NT 5.1 Display Path (Windows 2000 Pro SP4 x86 & XP Pro SP3 x86)

Shared x86 display utility (`GXPDISP.EXE`) and opt-in bounded Bochs VBE display
miniport (`gxpvbe.sys` + `gxpvbe.inf`) targeting **Windows 2000 Pro SP4 x86
(NT 5.0.2195)** and **Windows XP Pro SP3 x86 (NT 5.1.2600)** on AuroraCsm.

See [FAILURES.md](FAILURES.md) for the pre-implementation failure-mode register
(F01-F28) and test coverage matrix.

## Architecture & Hardware Boundary

From the AuroraCsm and Glass9x display ABI:

- **Emulated PCI adapter (`00:02.0`)**: `PCI\VEN_1234&DEV_1111&SUBSYS_11001AF4&REV_02`
  (PCI class `03/00/00`), BAR0 prefetchable 32-bit LFB (`16 MiB` baseline,
  `32 MiB` on the J516c native panel firmware overlay), Bochs VBE Dispi I/O
  ports `0x01CE` / `0x01CF..0x01D0` (`ID = 0xB0C5`, reg `10 = VRAM / 64 KiB`).
- **ARM64 DCP ownership**: ARM64 firmware owns Apple DCP, DART, RTKit, panel
  brightness chords, and 120 Hz swap cadence. Neither `gxpvbe.sys` nor
  `GXPDISP.EXE` touches Apple DCP MMIO or guessed physical addresses.
- **Inbox recovery preservation**: Inbox `vga.sys`, `vgasave.sys`,
  `framebuf.dll`, and `display.inf` are never modified or overwritten.
  `gxpvbe.inf` pairs `gxpvbe.sys` with unmodified inbox `framebuf.dll`, uses
  `StartType = 3` (`SERVICE_DEMAND_START`), `ErrorControl = 0`, `VgaCompatible = 0`,
  and never adds `gxpvbe` to `SafeBoot`. Safe Mode / VGA Mode (F8) always falls
  back to untouched inbox `vga.sys` / `vgasave.sys`.

## Bounded NT5 Miniport (`gxpvbe.sys` + `gxpvbe.inf`)

- Links strictly against Win2K + WinXP baseline `VIDEOPRT.SYS` exports only
  (zero `ntoskrnl.exe` / `hal.dll` / XP-only imports).
- `DriverEntry` tries `SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA` and falls back
  to `SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA` on `STATUS_REVISION_MISMATCH`
  for Windows 2000 SP4 compatibility.
- `HwFindAdapter` verifies PCI `1234:1111` (class `03/00`, Type 0), PnP-assigned
  BAR0, and BGA I/O port range `0x01CE..0x01D0` before probing BGA ID
  (`0xB0C2..0xB0C5`) and clamping `VerifiedApertureBytes = min(BAR0, BGA[10] * 64 KiB)`.
- Exposes direct-color 32-bpp XRGB8888 modes (AuroraCsm zero-copy fast path,
  including `1728x1117x32` half-Retina on 16 MiB and `3456x2234x32` native
  J516c Retina **only** when verified aperture >= 30,882,816 B / 32 MiB) plus
  16-bpp RGB565 modes bounded to `<= 1280x1024` (staying inside AuroraCsm's
  `RenderBuf`).
- Publishes read-only verified telemetry (`GlassXP.BgaId`, `GlassXP.Bar0Base`,
  `GlassXP.Bar0Length`, `GlassXP.BgaMemBytes`, `GlassXP.VerifiedApertureBytes`,
  `GlassXP.ModeCount`, `GlassXP.DriverVersion`) to its device key via
  `VideoPortSetRegistryParameters` for `GXPDISP.EXE` integration.
- `HwResetHw` disables BGA (`ENABLE = 0`) and returns `FALSE` so HAL restores
  80x25 VGA text mode via `INT 10h` Mode `03h` on bugcheck/shutdown/reboot.

## Display Utility (`GXPDISP.EXE`)

Zero-CRT i386 Win32 console utility (`subsystem console:5.0`, Win2K+XP ANSI
imports only, zero raw hardware I/O):

```bat
REM Read-only audit of OS, Safe Mode, active driver, gxpvbe telemetry, inbox recovery, DPI & metrics
GXPDISP.EXE status /out:C:\GXP\DISP01.TXT

REM Enumerate available display modes with aperture and J516c Retina readiness
GXPDISP.EXE modes /out:C:\GXP\MODES01.TXT

REM Dry-run CDS_TEST validation without changing screen
GXPDISP.EXE test 1728 1117 32 /dryrun

REM Safe temporary live mode test with 4-corner + cursor probe and automatic revert
GXPDISP.EXE test 1728 1117 32 /probe /timeout:15 /out:C:\GXP\TEST1728.TXT

REM Opt-in persistent mode change (commits registry ONLY if user presses Y before timeout)
GXPDISP.EXE test 1728 1117 32 /persist /timeout:15

REM Bounded noninteractive lab exercise (prefers 1728x1117 or highest <=1920x1200, favors 32 bpp;
REM tests, switches, verifies geometry + 5-point GDI pixel exercise, holds 3s for firmware VBE
REM sampling, restores & verifies original settings without persisting; exit 0=PASS, 1-90=error)
GXPDISP.EXE exercise /out:C:\GXP\EX01.TXT

REM Opt-in NT5 DPI preset (96/120/144/192) with atomic one-time backup & optional shell metrics
GXPDISP.EXE dpi status
GXPDISP.EXE dpi set 192 /metrics
GXPDISP.EXE dpi restore

REM Concrete NT5 driver & inbox recovery integration check
GXPDISP.EXE driver /out:C:\GXP\DRV01.TXT
```

Mutating actions (`test`, `exercise`, `dpi set`, `dpi restore`) refuse in Safe
Mode unless `/allow-safemode` is explicitly passed. Exit codes: `0` = PASS,
`1` = FAIL or refused (`exercise` returns distinct small numeric codes `10-70`),
`2` = argument/output error.

## Build and Verification

From this directory (or repository root via `make -C drivers/display`):

```sh
make -C drivers/display all
make -C drivers/display verify
```

Outputs:

- `../../build/GXPDISP.EXE` — NT 5.0/5.1 x86 display utility
- `../../build/display/gxpvbe.sys` — opt-in bounded NT 5.0/5.1 display miniport
- `../../build/display/gxpvbe.inf` — opt-in Win2K/WinXP INF pairing with inbox `framebuf.dll`
- `../../build/display/verify-report.json` — repeatable verification artifact
  covering cross-build PE/checksum/import/ISA/INF checks and host E2E emulation
  of both `gxpvbe.c` and `gxpdisp.c`

## Guest Install & Rollback (Disposable Disk Copy Only)

The status probe ran on both [offline desktops](../../docs/j516c.md). Windows
2000 SP4 also passed a manual miniport install, a 16 MiB aperture check,
and an 800×600×32 mode switch with cursor and corner verification under
QEMU. The J516c subsequently reported 800×600 VBE on that copy. XP SP3 later ran with the miniport on a separate disposable checkpoint.
The XP x64 desktop runs used a different display path. Use only a
disposable guest copy with physical storage disabled.

1. Capture baseline inbox status before installing anything:
   `GXPDISP.EXE status /out:C:\GXP\DISP_BASE.TXT`
2. Opt-in manual install: Device Manager -> Display Adapters -> Update Driver ->
   Have Disk -> select `gxpvbe.inf` (with `gxpvbe.sys` in the same folder) ->
   restart.
3. Verify integration and bounded aperture:
   `GXPDISP.EXE driver /out:C:\GXP\DRV_POST.TXT` and
   `GXPDISP.EXE modes /out:C:\GXP\MODES_POST.TXT`
4. Test modes safely (`GXPDISP.EXE test 1728 1117 32 /probe`) and optional DPI
   with restore (`GXPDISP.EXE dpi set 192 /metrics` -> verify -> `GXPDISP.EXE dpi restore`).
5. Rollback: Device Manager -> Roll Back Driver / Uninstall, or boot Safe Mode
   (F8) to recover via untouched inbox `vga.sys` / `vgasave.sys`, or discard the
   disposable copy.
