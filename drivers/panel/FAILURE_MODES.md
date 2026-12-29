# GlassXP DCP Panel Failure Modes (Pre-Implementation Register)

Written before implementation of `drivers/panel/` and the `drivers/bridge/` panel
IOCTL dispatch to guide both fail-closed kernel validation and the host
end-to-end verification suite.

Hardware contract (32-bit x86 I/O ports, Ring 0 only inside `GXP.SYS`):
- `0x50D0` (RO): returns `0x31505844` (`"DXP1"` LE) iff DCP panel is live with a
  real measured refresh rate.
- `0x50D4` (RO): returns measured refresh rate in Hz (e.g. `120`).
- `0x50D8` (RO): returns last confirmed brightness in whole nits, or `0` when
  unavailable.
- `0x50DC` (RW): read returns `0` (ready), `1` (busy), `2` (failure), or
  `0xFFFFFFFF` (absent). Write `1` (+25 nits) or `2` (-25 nits) **only** when
  live (`0x50D0 == DXP1`) and ready (`0x50DC == 0`); bounded by built-in DCP
  limits.

## Bridge & Kernel Failure Modes

| ID | Failure Mode | Required Fail-Closed Behavior |
| --- | --- | --- |
| P01 | Generic PC / non-J516c board / missing `GXP1` | Bridge `DriverEntry` refuses startup (`STATUS_NO_SUCH_DEVICE`). Even inside `control()`, panel IOCTLs independently require `chip == 0x6031 && board == 0x46`, returning `STATUS_NOT_SUPPORTED` otherwise with zero port accesses. |
| P02 | Non-administrator caller or secondary device name | `IRP_MJ_CREATE` rejects non-admin callers, non-empty `FileName`, and `RelatedFileObject` with `STATUS_ACCESS_DENIED`. |
| P03 | Read-only handle attempting step write | `GXP_IOCTL_PANEL_STATUS` uses `GXP_READ` (`FILE_READ_ACCESS`); `GXP_IOCTL_PANEL_STEP` uses `GXP_RDWR` (`FILE_READ_ACCESS \| FILE_WRITE_ACCESS`). Read-only handles can never reach `GxpPanelStep`. |
| P04 | Invalid input/output lengths or NULL buffer | `GXP_IOCTL_PANEL_STATUS` requires `in == 0`, `out == 32` (`STATUS_INVALID_PARAMETER` / `STATUS_INFO_LENGTH_MISMATCH`). `GXP_IOCTL_PANEL_STEP` requires `in == 16`, `out == 32`. Zero port accesses on mismatch. |
| P05 | Invalid ABI header, nonzero reserved, or illegal direction | `GxpPanelStep` validates `version == 1`, `size == 16`, `reserved == 0`, `direction in {1, 2}`. Rejects `0`, `3`, `0xFFFFFFFF`, wrong version/size, or nonzero reserved with `STATUS_INVALID_PARAMETER` and zero port accesses. |
| P06 | Aliased `METHOD_BUFFERED` request/reply buffer corruption or residue | `GxpPanelStep` copies `GXP_PANEL_STEP_REQ` to stack and scrubs the buffer before any I/O; `bridge.c` zeroes any bytes past `*done` on both success and failure. |
| P07 | Absent firmware panel interface (`0x50D0 == 0xFFFFFFFF`, `0x50DC == 0xFFFFFFFF`) | `GxpPanelStatus` returns `STATUS_SUCCESS` with `magic = 0xFFFFFFFF`, `hw_status = 0xFFFFFFFF`, `FLAG_ABSENT`, `FLAG_LIVE = 0`, `refresh_hz = 0`, `brightness_nits = 0`. `GxpPanelStep` returns `STATUS_NO_SUCH_DEVICE` with zero port writes. |
| P08 | DCP not live / unmeasured rate (`0x50D0 != 0x31505844`) | `GxpPanelStatus` never sets `FLAG_LIVE`, zeroes `refresh_hz` and `brightness_nits`, and does not read `0x50D4`/`0x50D8`. `GxpPanelStep` refuses (`STATUS_DEVICE_NOT_READY` or `STATUS_IO_DEVICE_ERROR` if `hw_status == 2`) with zero port writes. |
| P09 | Hardware `BUSY (1)` or `FAILURE (2)` or malformed status (`3..0xFFFFFFFE`) before write | `GxpPanelStep` refuses with `STATUS_DEVICE_BUSY` (busy), `STATUS_IO_DEVICE_ERROR` (failure), or `STATUS_DEVICE_DATA_ERROR` (malformed status) with zero writes to `0x50DC`. |
| P10 | Invalid refresh rate (`0`, `0xFFFFFFFF`, `> 1000`) or invalid nits (`> 4000`, `0xFFFFFFFF`) despite `DXP1` | `panel_snapshot_hw` sets `FLAG_DATA_INVALID`, withholds `FLAG_LIVE`, and `GxpPanelStep` refuses (`STATUS_DEVICE_DATA_ERROR`) with zero port writes. `brightness_nits == 0` is explicitly allowed as "unavailable" (`FLAG_NITS_VALID` clear, `FLAG_DATA_INVALID` clear). |
| P11 | Torn snapshot (`0x50D0` drops `DXP1` between start and end of read) | `panel_snapshot_hw` re-reads `0x50D0` after `0x50D4`/`0x50D8`/`0x50DC`. If `magic2 != DXP1`, discards rate/nits, clears `FLAG_LIVE`, and refuses writes. |
| P12 | Post-write hardware failure or dropped `DXP1` | If the immediate non-blocking post-write snapshot sees `FAILURE`, `ABSENT`, `DATA_INVALID`, or lost `LIVE`, `GxpPanelStep` returns `STATUS_IO_DEVICE_ERROR` without spinning in Ring 0. |
| P13 | Concurrent panel writers / independent owner cleanup | `BRIDGE.panel` enforces a single exclusive step owner (`STATUS_SHARING_VIOLATION` for foreign handles). Read-only `GXP_IOCTL_PANEL_STATUS` remains available to readers. `IRP_MJ_CLEANUP` releases only `b->panel` when `b->panel == file`, never closing `b->gpu` or `b->wifi` and never issuing spontaneous brightness writes on handle close. Rejected invalid requests do not hijack an unclaimed `b->panel`. |
| P14 | Arbitrary port access or non-32-bit I/O | `panel_kernel.c` accesses strictly `{0x50D0, 0x50D4, 0x50D8, 0x50DC}` via 32-bit `READ_PORT_ULONG`/`WRITE_PORT_ULONG` and writes strictly `{1, 2}` to `0x50DC` only. |
| P15 | Missing new BIOS capability bit must not block panel | Neither `bridge.c` nor `GXPPANEL.EXE` requires a new `GXP_CAP_*` bit; existing J516c `GXP1` (`chip == 0x6031`, `board == 0x46`) plus live `DXP1` signature suffices. |

## User-Mode Tool Failure Modes (`GXPPANEL.EXE`)

| ID | Failure Mode | Required Fail-Closed Behavior |
| --- | --- | --- |
| U01 | Unsupported OS (non-NT5, Server, wrong build/SP) | Refuses before opening `\\.\GlassXP`, emits sanitized `OS=UNSUPPORTED`, exits `1`. |
| U02 | Invalid, missing, or conflicting CLI arguments | Emits usage, performs zero device I/O, exits `2`. |
| U03 | Bridge absent, access denied, or legacy bridge lacking panel IOCTL | Reports exact sanitized status (`BRIDGE=UNAVAILABLE`, `BRIDGE=ACCESS_DENIED`, or `PANEL_IOCTL=UNSUPPORTED`) and exits `1`. |
| U04 | `/probe` on generic PC, absent `DXP1`, `FAILURE` state, or invalid rate | Opens bridge with `GENERIC_READ` only (never `GENERIC_WRITE`), reports raw status fields, emits `PANEL_PROBE=UNAVAILABLE` or `PANEL_PROBE=FAIL`, exits `1`. |
| U05 | `/probe` with live `DXP1`, valid Hz, and `brightness_nits == 0` (unavailable) | Succeeds read-only (`PANEL_LIVE=1`, `PANEL_BRIGHTNESS_NITS=0`, `PANEL_BRIGHTNESS_VALID=0`, `PANEL_PROBE=PASS`, exit `0`). |
| U06 | `/test` when initial brightness is unavailable (`0`), or hardware is `BUSY`/`FAILURE`/`ABSENT` | Refuses before any write (`PANEL_TEST=REFUSED_*`), exits `1`. |
| U07 | `/test` direction boundary at 45 nits | `initial_nits >= 45`: plans `down_then_up` (`-25` then `+25`, safe at `45 -> 20 -> 45` and at ceiling `max -> max-25 -> max`). `1 <= initial_nits < 45`: plans `up_then_down` (`+25` then `-25`, safe at `20 -> 45 -> 20` and `44 -> 69 -> 44`). |
| U08 | `/test` asynchronous firmware completion (`BUSY -> READY`) | Polls `GXP_IOCTL_PANEL_STATUS` in user mode (`Sleep(25)`) up to bounded timeout (default `3000 ms`, wrap-safe `GetTickCount()`). Timeout aborts cleanly without issuing Step 2. |
| U09 | `/test` Step 1 completes `READY` but brightness is **unchanged** (`mid == initial`) | Avoids blind restore! Does **not** issue Step 2, emits `PANEL_STEP1=UNCHANGED` and `PANEL_RESTORE=SKIPPED_UNCHANGED`, `PANEL_TEST=FAIL`, exits `1`. |
| U10 | `/test` Step 1 moves in the **wrong direction** or brightness drops to `0` | Avoids blind restore! Does **not** issue Step 2, emits `PANEL_RESTORE=SKIPPED_WRONG_DIRECTION` or `SKIPPED_NO_BRIGHTNESS`, `PANEL_TEST=FAIL`, exits `1`. |
| U11 | `/test` Step 1 moves in expected direction by non-25 delta, or Step 2 fails / restores wrong value | Always attempts Step 2 restore if Step 1 moved in expected direction; requires both exact 25-nit step and exact `final == initial` restoration for `PANEL_TEST=PASS` (exit `0`), else exits `1`. |
| U12 | NT 5.0 ABI / import / ISA / privacy regression | Built as zero-CRT i486 PE32 (`console:5.0`, `KERNEL32.dll` imports only, timestamp `0`, zero ring-3 `in`/`out`, non-zero `BaseOfData`). Reports emit fixed ASCII `KEY=VALUE` lines with zero local paths, hostnames, or raw addresses. |
