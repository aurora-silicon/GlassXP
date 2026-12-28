# GlassXP NT5 DCP Panel Status & Control (`GXPPANEL.EXE`)

Shared Windows 2000 Professional SP4 (NT 5.0.2195) and Windows XP Professional
SP3 (NT 5.1.2600) x86 panel status and bounded brightness control for the J516c
internal DCP panel via the central [GlassXP kernel bridge](../bridge/README.md).

See [FAILURE_MODES.md](FAILURE_MODES.md) for the pre-implementation failure-mode
register (`P01`–`P15`, `U01`–`U12`).

## Firmware Port Contract (`DXP1`, Ring 0 Only)

ARM64 firmware owns Apple DCP, RTKit, DART, backlight limits, and scanout
timing. `GXP.SYS` (`panel_kernel.c`) accesses only four fixed 32-bit x86 I/O
ports after verifying J516c identity (`chip == 0x6031`, `board == 0x46`) and the
live `DXP1` signature (no new BIOS capability bit required):

| Port | Width | Access | Semantics |
| --- | --- | --- | --- |
| `0x50D0` | 32-bit | RO | Returns `0x31505844` (`"DXP1"` LE) iff DCP panel is live with a real measured refresh rate |
| `0x50D4` | 32-bit | RO | Measured refresh rate in Hz (e.g. `120`) |
| `0x50D8` | 32-bit | RO | Last confirmed brightness in whole nits, or `0` when unavailable |
| `0x50DC` | 32-bit | RW | Read: `0` ready, `1` busy, `2` failure, `0xFFFFFFFF` absent. Write (only when live & ready): `1` (`+25` nits) or `2` (`-25` nits) |

## Bridge IOCTLs (`include/gxp.h`, `drivers/panel/panel_abi.h`)

- `GXP_IOCTL_PANEL_STATUS` (`GXP_READ(0x805)`): `METHOD_BUFFERED`, `FILE_READ_ACCESS`
  only, `0`-byte input, exact `32`-byte `GXP_PANEL_STATUS` output. Does not claim
  exclusive ownership; safe for read-only `/probe` handles.
- `GXP_IOCTL_PANEL_STEP` (`GXP_RDWR(0x806)`): `METHOD_BUFFERED`,
  `FILE_READ_ACCESS | FILE_WRITE_ACCESS`, exact `16`-byte `GXP_PANEL_STEP_REQ`
  input (`direction` strictly `1` or `2`), exact `32`-byte `GXP_PANEL_STATUS`
  output. Enforces a single exclusive panel step owner (`BRIDGE.panel`),
  independent of GPU and Wi-Fi owners, cleared on `IRP_MJ_CLEANUP` without
  issuing spontaneous brightness writes. Non-blocking in Ring 0.

## Utility Usage (`GXPPANEL.EXE`)

Zero-CRT i486 PE32 console executable (`subsystem console:5.0`, `KERNEL32.dll`
imports only, zero Ring-3 port I/O):

```bat
REM Read-only J516c DCP status probe (opens \\.\GlassXP with GENERIC_READ only)
GXPPANEL.EXE /probe

REM Reversible +/-25 nit brightness test (DOWN->UP when >=45 nits, else UP->DOWN)
REM Refuses when busy/unavailable/no brightness; skips restore if Step 1 is unchanged
GXPPANEL.EXE /test

REM Explicit single bounded brightness steps (+25 / -25 nits)
GXPPANEL.EXE /up
GXPPANEL.EXE /down

REM Optional sanitized ASCII report output and bounded poll timeout (100..15000 ms)
GXPPANEL.EXE /probe /out:C:\GXP\PANEL.TXT
GXPPANEL.EXE /test /timeout:3000 /out:C:\GXP\PANELTST.TXT
```

Exit codes: `0` = PASS, `1` = unavailable/refused/failure, `2` = usage/argument
or output file write error.

## Build and Verification

```sh
make -C drivers/bridge all
make -C drivers/panel all verify e2e
```

For an isolated build outside the repository `build/` directory:

```sh
make -C drivers/bridge OUT=/tmp/gxp-panel/bridge all
make -C drivers/panel OUT=/tmp/gxp-panel/GXPPANEL.EXE TEST_DIR=/tmp/gxp-panel/e2e \
  BRIDGE_SYS=/tmp/gxp-panel/bridge/GXP.SYS REPORT=/tmp/gxp-panel/panel-report.json e2e
```
