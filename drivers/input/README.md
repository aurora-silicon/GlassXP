# GlassXP NT 5.0 Trackpad Helper and Diagnostic CLI (`GXPINPUT.EXE`)

Shared **Windows 2000 Professional SP4 (`5.0.2195`)** and **Windows XP Professional SP3 (`5.1.2600`)** x86 user-mode trackpad helper and read-only input diagnostic CLI for Apple silicon Macs under AuroraCsm.

- **Single shared binary (`../../build/GXPINPUT.EXE`)**: Native PE32 x86 (`-march=i486`, subsystem `5.0`, ANSI, zero CRT), statically importing only Windows 2000-present Win32 APIs (`ADVAPI32.dll`, `GDI32.dll`, `KERNEL32.dll`, `SHELL32.dll`, `USER32.dll`).
- **Two-finger scroll fallback via `GlassXP` kernel bridge**: Reads the 16-byte `G9TP` block strictly through `CreateFileA(GXP_PATH, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)` and `DeviceIoControl(GXP_IOCTL_TRACKPAD)` (zero input, exact 16-byte output). Performs **zero direct physical memory reads and zero port I/O**.
- **No double scroll**: Automatically suppresses fallback scroll injection whenever inbox PS/2 IntelliMouse wheel support or any other native wheel is active (`SM_MOUSEWHEELPRESENT != 0`), whenever firmware clears `G9TP` bit 0, or whenever Microsoft IntelliPoint (`MouseZ` / `MSH_WHEELSUPPORT_MSG`) reports wheel support.
- **Diagnostic CLI & optional desktop settings**: Provides non-interactive read-only `/probe`, `/status`, `/sample:<N>`, and bounded privacy-safe `/observe:<seconds>` Win32 input verification alongside optional tray/Settings UI, global `Ctrl+Alt` shortcuts, and per-guest `GXPINPUT.INI` persistence. When unconfigured (`default`), performs zero disk writes and zero `SystemParametersInfoA` mutations.

## Failure modes (documented before implementation)

1. **Unsupported OS / non-NT host**: Running on Windows 9x or NT < 5.0 could misread registry/driver state or rely on absent `SPI_GETMOUSESPEED`/`SPI_SETMOUSESPEED`. Guard: `GetVersionExA` validates `VER_PLATFORM_WIN32_NT` and `dwMajorVersion >= 5` before opening `GXP_PATH`, reading registry keys, or mutating settings; resident mode fails closed with exit code `1` and zero side effects, while diagnostic CLI reports `OS_SUPPORTED=0` and `DIAG_RESULT=FAIL`.
2. **Duplicate scrolling when inbox PS/2 wheel or USB/IntelliPoint wheel is active**: Both Windows 2000 Pro SP4 and Windows XP Pro SP3 ship `i8042prt.sys`, which normally probes PS/2 IntelliMouse (`MouseId 0x03`, 4-byte wheel packets) and sets `SM_MOUSEWHEELPRESENT=1` while firmware clears `G9TP` bit 0. A USB HID mouse can also set `SM_MOUSEWHEELPRESENT=1` while `G9TP` bit 0 remains `1`. Guard: every poll suppresses fallback whenever `(G9TP.flags & 1) == 0`, `GetSystemMetrics(SM_MOUSEWHEELPRESENT) != 0`, or IntelliPoint `MSH_WHEELSUPPORT_MSG` responds non-zero; suppressed mode immediately disarms, zeroes fractional carry, re-baselines `counter`, drops to 500 ms idle cadence, and emits zero scroll messages.
3. **Missing, unloaded, or restarting `GlassXP` bridge device (`\\.\GlassXP`)**: Ring-3 processes on NT 5.0 cannot read physical address `0x000FD040` or i8042 ports `0x60`/`0x64` directly without faulting. Guard: all `G9TP` access goes solely through `CreateFileA(GXP_PATH, ...)` and `DeviceIoControl(GXP_IOCTL_TRACKPAD)`. Bare launch without a readable valid `G9TP` block exits `0` quietly with zero OS mutations. If `DeviceIoControl` fails mid-session (e.g., bridge stop/restart), the stale handle is closed immediately, scrolling disarms, cadence drops to 500 ms idle, and subsequent idle ticks retry `CreateFileA`; reconnection always takes a fresh `counter` baseline so accumulated ticks are never replayed.
4. **Truncated, oversized, or corrupted `G9TP` read**: A buggy/uninitialized provider could return `< 16` bytes, wrong magic, wrong version/size, or non-zero reserved bytes. Guard: decode explicitly from raw `BYTE[16]` little-endian bytes and require `DeviceIoControl == TRUE`, `bytes_returned == 16`, `magic == 0x50543947` (`"G9TP"`), `version == 1`, `size == 16`, and `reserved == 0` on every read; any failure disarms scrolling and reports an explicit status (`SHORT_READ`, `BAD_MAGIC`, `BAD_VERSION`, `BAD_SIZE`, `NONZERO_RESERVED`).
5. **Stale delta replay, 32-bit counter wraparound, implausible jumps, or burst floods**: Re-arming after pause/suppression/reconnect or crossing `0xFFFFFFFF <-> 0x00000000` can cause jumps or wrong-direction scroll. Guard: disarm and re-baseline on startup, reconnect, `flags` change, native-wheel transition, pause/resume, or config update; compute wrap-safe unsigned modular deltas (`c - last`), discard raw jumps `> 64`, clear opposite-sign fractional carry on reversal in `0.5x`/`page` modes, and cap per-poll bursts (`12` lines at `0.5x`/`1x`, `18` lines at `2x`/`3x`, `4` pages in `page` mode).
6. **Hung, hidden, disabled, transparent, or non-scrollable target windows**: Blocking `SendMessage` can hang the helper; sending `WM_VSCROLL` to a `BS_GROUPBOX` or `#32770` dialog misroutes or leaks scroll. Guard: hit-test past transparent/groupbox siblings, skip hidden/disabled/self windows, bound ancestor traversal to 32 levels and top-level boundaries, require verified `WS_VSCROLL` + `GetScrollInfo` scrollable range (or vertical child `ScrollBar`), fall back to `WM_MOUSEWHEEL` solely for `Internet Explorer_Server` when no `WS_VSCROLL` control matches (never both), and deliver all messages with `SendMessageTimeoutA(..., SMTO_ABORTIFHUNG, 100 ms, ...)`.
7. **Unintended mutation of default OS pointer speed or permanent registry clobber**: Applying `SPI_SETMOUSE`/`SPI_SETMOUSESPEED`/`SPI_SETWHEELSCROLLLINES` on unconfigured startup or with `SPIF_UPDATEINIFILE` would alter Windows Control Panel defaults. Guard: zero `SPI_SET*` calls when options are `default`; capture original boot-time `SPI_GET*` values lazily before the first non-default override; apply live changes with `SPIF_SENDCHANGE` only; restore captured originals on returning to `default`, `/reset`, or explicit `/exit`.
8. **Duplicate resident instances**: Launching twice would double fallback scroll rate and contest the tray icon and hotkeys. Guard: named mutex `GlassXPTrackpadHelper`; a second bare launch exits `0` quietly. Control CLI flags use registered IPC messages (`SendMessageTimeoutA`, 500 ms).
9. **Read-only executable directory, corrupt INI, or privacy leaks**: Running from read-only media or a user profile directory must not fail silently or leak local usernames into reports. Guard: zero INI writes on unconfigured launch; fallback from executable directory to `%WINDIR%\GXPINPUT.INI` when unwritable; strict allowlist parsing with safe defaults on corrupt values; diagnostic reports emit only `INI_SCOPE` (`EXE_DIR`/`WINDIR`/`CUSTOM`/`NONE`) and sanitized integers/enums (zero paths, usernames, serials, or typed key contents).
10. **Post-Windows 2000 static imports, CRT dependency, or unauthorized instructions**: Static `AttachConsole` (XP 5.1+) breaks Windows 2000 Pro SP4; CRT DLLs or SSE/CMOV/port-IO instructions violate NT 5.0 portability and safety. Guard: dynamically resolve `AttachConsole` via `GetProcAddress` only when needed on XP+; enforce Windows 2000 subsystem `5.0`, strict Win2k import allowlist, zero CRT, zero non-i486 opcodes, and zero `in`/`out` port instructions in `make verify`.
11. **Explorer restart / delayed taskbar and partial hotkey conflict**: Shell restart drops tray icons; another app may own one `Ctrl+Alt` shortcut. Guard: handle `TaskbarCreated` and retry on timer when `Shell_TrayWnd` appears; register each hotkey independently and report registered count (`N/7`).
12. **Unbounded wait, modal popup, privacy leak, or false positives in `/observe:<seconds>`**: An observation check that pops up a `MessageBoxA`, waits indefinitely, installs a global keyboard hook, records coordinates/keycodes, triggers on pre-held keys/stale `GetAsyncKeyState` latches, or accepts `G9TP` deltas when native Win32 wheel is active would fail privacy or reliability requirements. Guard: bound `<seconds>` strictly to `1..120` (default `15`), open stdout or `/out:<file>` with `allow_msgbox = 0` before waiting (failing fast with exit `2` on unredirected Win2000 GUI launch without `/out:`), install only `WH_MOUSE_LL` with non-NULL `GetModuleHandleA(NULL)` (required on NT 5.0) driven by a 20 ms thread timer (zero global keyboard hooks), query `GetAsyncKeyState` solely for `VK_TAB` and the secondary mouse button (`SM_SWAPBUTTON`-aware) after clearing stale LSB latches at `t = 0`, emit only sanitized booleans (`MOTION`, `SECONDARY_CLICK`, `WHEEL_GESTURE`, `TAB`) with zero coordinates/keys/counts, and require Win32 `WM_MOUSEWHEEL` whenever `NATIVE_WHEEL=1` (accepting validated `G9TP` fallback deltas only when `NATIVE_WHEEL=0`).

## Gestures, right-click, and keys on Windows 2000 / XP

AuroraCsm owns Apple MTP hardware access on ARM64 and presents standard PC i8042 keyboard (`0x60`/`0x64`, IRQ 1) and PS/2 AUX mouse (`0x60`/`0x64`, IRQ 12) controllers to x86 Windows 2000 and XP, plus the read-only 16-byte `G9TP` block surfaced to NT 5.0 user mode through `\\.\GlassXP`.

| Input surface | Owner | Windows 2000 Pro SP4 (`5.0.2195`) & Windows XP Pro SP3 (`5.1.2600`) behavior |
| --- | --- | --- |
| **One-finger pointer & left-click** | AuroraCsm MTP -> i8042 AUX -> inbox `i8042prt.sys` + `mouclass.sys` | Works natively without `GXPINPUT.EXE` (`ACPI\PNP0F13` or `Root\*PNP0F13`/`*PNP0F0E`). Preserves firmware's 1-finger movement and click/drag behavior. |
| **Right-click (two-finger tap & two-finger physical click)** | AuroraCsm MTP -> i8042 AUX right mouse button | A quick two-finger tap or a physical click with two fingers resting on the trackpad sends the standard PS/2 right mouse button (`WM_RBUTTONDOWN`/`WM_RBUTTONUP`). Works natively without `GXPINPUT.EXE`; cursor remains stationary during two-finger gestures. |
| **Two-finger vertical scroll (native wheel)** | AuroraCsm i8042 IntelliMouse (`200, 100, 80 -> MouseId 0x03`) -> inbox `i8042prt.sys` | Active by default on Windows 2000 SP4 and XP SP3 when `i8042prt\Parameters\EnableWheelDetection` is `2` (default) or `1`. Firmware sends 4-byte PS/2 wheel packets (`WM_MOUSEWHEEL`) and clears `G9TP` bit 0. `GXPINPUT.EXE` detects `SM_MOUSEWHEELPRESENT=1` and/or `G9TP` bit `0 == 0` and stays suppressed at 500 ms idle (**zero double scroll**). |
| **Two-finger vertical scroll (`G9TP` fallback)** | AuroraCsm `G9TP` -> `GlassXP` bridge (`GXP_IOCTL_TRACKPAD`) -> `GXPINPUT.EXE` | Activates automatically only when native wheel support is absent (`SM_MOUSEWHEELPRESENT == 0`, IntelliPoint absent) **and** `G9TP` bit 0 is `1` (for example, `i8042prt\Parameters\EnableWheelDetection = 0` or a forced 3-byte PS/2 mouse driver). Polls `GXP_IOCTL_TRACKPAD` every 40 ms and injects `WM_VSCROLL` to the scrollable control under the cursor (or `WM_MOUSEWHEEL` solely for `Internet Explorer_Server` when no `WS_VSCROLL` target matches). |
| **Horizontal scroll, pinch/zoom, 3/4-finger gestures, palm rejection** | Not exposed to NT 5.0 guests | `G9TP` v1 carries only a single cumulative vertical line counter and 16-bit flags. Raw MTP contact geometry (`TouchMajor`, coordinates, edge zones) stays in ARM64 firmware; genuine palm rejection belongs in Mu's `AuroraMtpDecodeTrackpadReport`, not guest hooks. |
| **Standard keyboard & modifiers** | AuroraCsm MTP -> i8042 Set 1 -> inbox `i8042prt.sys` + `kbdclass.sys` | Standard keys and Left/Right Ctrl, Shift, Alt, and Windows/GUI modifiers work via inbox PS/2 (`ACPI\PNP0303` or `Root\*PNP0303`). Requires firmware with full legacy make/break key transitions. |
| **MacBook `Fn` navigation, brightness & keyboard backlight keys** | ARM64 firmware (`AuroraMtp` / `AuroraCsm`) | On baseline AuroraCsm builds without the ARM64 MTP key translator, non-`0x01` HID reports (Consumer/Vendor IDs `0x0C`/`0xFF`) are dropped and no guest backlight/brightness ABI is exposed (`AuroraKblHwLib` and DCP brightness are not exposed via `G9TP` or ACPI `_BCL`/`_BCM`). On firmware builds that include the ARM64 translator (see the [local panel overlay](../../firmware/panel/)), plain `F1`–`F12` pass through to Windows, `Fn+F1`/`Fn+F2` adjust internal panel brightness on ARM64 without leaking break codes to Windows, `Fn+Backspace` sends `Delete`, and `Fn+Arrow` sends `Home`/`End`/`Page Up`/`Page Down`. Keyboard backlight remains ARM64-only and unexposed to Windows guests. `GXPINPUT.EXE` installs no global keyboard hooks and never fakes brightness via gamma/palette changes. |
| **Optional `GXPINPUT.EXE` shortcuts (`Ctrl+Alt`)** | `GXPINPUT.EXE` (`RegisterHotKey`, optional) | Silent `Ctrl+Alt` chords (disable via Settings UI or `/hotkeys:0`): `Ctrl+Alt+T` toggle Settings UI, `Ctrl+Alt+-` / `Ctrl+Alt+=` pointer speed slower/faster, `Ctrl+Alt+Down` / `Ctrl+Alt+Up` scroll speed slower/faster, `Ctrl+Alt+D` toggle fallback scroll direction (`natural`/`classic`), `Ctrl+Alt+0` reset all options to defaults. |

## OS compatibility matrix

| Guest OS | Default inbox PS/2 stack | Expected `GXPINPUT.EXE` behavior |
| --- | --- | --- |
| **Windows 2000 Pro SP4 (`5.0.2195`, x86)** — default PS/2 wheel | `i8042prt.sys` negotiates IntelliMouse (`MouseId 0x03`), `SM_MOUSEWHEELPRESENT=1`, `G9TP` bit 0 cleared | Native `WM_MOUSEWHEEL` handles scrolling; `GXPINPUT.EXE` stays in `NATIVE_SUPPRESSED` (500 ms idle, zero injected scroll). Pointer speed (`SPI_SETMOUSE` + `SPI_SETMOUSESPEED`) and native wheel lines (`SPI_SETWHEELSCROLLLINES`) remain optionally configurable. Diagnostic CLI uses `/out:<file>`, `/status:<file>`, or redirected stdout (`>`). |
| **Windows 2000 Pro SP4 (`5.0.2195`, x86)** — 3-byte PS/2 (`EnableWheelDetection=0` or non-wheel driver) | 3-byte PS/2 (`MouseId 0x00`), `SM_MOUSEWHEELPRESENT=0`, `G9TP` bit 0 set | `GXPINPUT.EXE` enters `FALLBACK_ACTIVE` (40 ms cadence via `GXP_IOCTL_TRACKPAD`), delivering configurable two-finger vertical scroll with zero double scroll. |
| **Windows XP Pro SP3 (`5.1.2600`, x86)** — default PS/2 wheel | `i8042prt.sys` negotiates IntelliMouse (`MouseId 0x03`), `SM_MOUSEWHEELPRESENT=1`, `G9TP` bit 0 cleared | Native `WM_MOUSEWHEEL` handles scrolling; `GXPINPUT.EXE` stays in `NATIVE_SUPPRESSED` (500 ms idle, zero injected scroll). Diagnostic CLI prints directly to unredirected `cmd.exe` via dynamically resolved `AttachConsole` as well as redirected stdout or `/out:<file>`. |
| **Windows XP Pro SP3 (`5.1.2600`, x86)** — 3-byte PS/2 (`EnableWheelDetection=0` or non-wheel driver) | 3-byte PS/2 (`MouseId 0x00`), `SM_MOUSEWHEELPRESENT=0`, `G9TP` bit 0 set | `GXPINPUT.EXE` enters `FALLBACK_ACTIVE` (40 ms cadence via `GXP_IOCTL_TRACKPAD`), delivering configurable two-finger vertical scroll with zero double scroll. |

## Kernel bridge ABI (`../../include/gxp.h`)

`gxpinput.c` includes `../../include/gxp.h` immediately after `<windows.h>` and opens the bridge read-only:

```c
CreateFileA(GXP_PATH, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            NULL, OPEN_EXISTING, 0, NULL);
DeviceIoControl(h, GXP_IOCTL_TRACKPAD, NULL, 0, raw, 16, &bytes_returned, NULL);
```

Validated 16-byte little-endian `G9TP` layout:

| Offset | Type | Validation / meaning |
| --- | --- | --- |
| `0` | `u32` | Magic: ASCII `G9TP` (`0x50543947`) |
| `4` | `u8` | Version: must be `1` |
| `5` | `u8` | Size: must be `16` |
| `6` | `u16` | Flags: bit 0 (`0x0001`) = `1` when 3-byte PS/2 fallback is enabled |
| `8` | `u32` | Cumulative 32-bit wraparound line counter (positive delta scrolls down, negative scrolls up) |
| `12` | `u32` | Reserved: must be `0` |

Diagnostic commands (`/probe`, `/status`) also optionally query `GXP_IOCTL_INFO` (validating `bytes == sizeof(GXP_INFO)`, `version == GXP_VERSION`, `size == sizeof(GXP_INFO)`) purely for reporting `GXP_INFO_CAP_TRACKPAD`; normal trackpad polling never requires `GXP_IOCTL_INFO`.

## Diagnostic CLI and helper options

All options accept `/` or `-` prefixes (case-insensitive). Diagnostic commands never spawn a resident background instance, never write `GXPINPUT.INI`, and never modify OS mouse/wheel settings.

| Command | Behavior & exit code |
| --- | --- |
| `GXPINPUT.EXE` | Start resident trackpad helper silently in background. Exits `0` immediately if already running or if `GXP_PATH` / valid `G9TP` is absent; exits `1` on unsupported OS or window/timer creation error. |
| `GXPINPUT.EXE /probe [/out:<file>]` (or `/probe:<file>`) | Non-interactive readiness check. Emits sanitized `KEY=VALUE` snapshot covering OS build/SP, Win32 keyboard/mouse/wheel metrics, read-only NT 5.0 `i8042prt`/`kbdclass`/`mouclass`/`mouhid` registry counts & `EnableWheelDetection`, `GXP_PATH` open + `GXP_IOCTL_TRACKPAD` validation, `SCROLL_MODE`, `DOUBLE_SCROLL_GUARD`, and config state. Exits `0` if ready (`NATIVE_WHEEL_OK` or valid `G9TP`), `1` if not ready/failed check, `2` on output/arg error. |
| `GXPINPUT.EXE /status [/out:<file>]` (or `/status:<file>`) | Non-interactive diagnostic snapshot using the same `KEY=VALUE` format. Exits `0` whenever the snapshot is written on NT 5.0+ (even if bridge is absent), `1` on unsupported OS or write failure. |
| `GXPINPUT.EXE /sample:<N> [/interval:<ms>] [/out:<file>]` | Live diagnostic poller (`N` in `1..1000`, `interval` in `20..2000` ms, default `100` ms). Calls `GXP_IOCTL_TRACKPAD` `N` times, validates every 16-byte read, and prints per-sample `flags`, `counter`, wrap-safe signed `delta`, `native_wheel`, and `mode` without injecting scroll events. Exits `0` if all samples read cleanly, `1` on bridge/validation failure, `2` on invalid args or output error. |
| `GXPINPUT.EXE /observe[:<sec>] [/out:<file>]` | Bounded, privacy-safe live Win32 input check (`sec` in `1..120`, default `15`). Never pops up a dialog or visible window, installs zero keyboard hooks, and reports only four booleans (`MOTION`, `SECONDARY_CLICK`, `WHEEL_GESTURE`, `TAB`) plus non-identifying OS/mode status directly to stdout or `/out:<file>` (never keys, keycodes, coordinates, or counts). Stops early once all four are seen. Exits `0` if all four are observed (`OBSERVE_RESULT=PASS`), `1` on partial/no input or unsupported OS (`OBSERVE_RESULT=FAIL`), `2` on invalid args or unavailable/unwritable output. |
| `GXPINPUT.EXE /settings` (or `/ui`, `/config`) | Open/focus the Settings window on the running instance (or start helper with Settings open). |
| `GXPINPUT.EXE /ptr:<slow\|gentle\|default\|fast\|fastest>` | Save pointer speed preset to `GXPINPUT.INI` and live-reload running instance. |
| `GXPINPUT.EXE /scroll:<slow\|default\|medium\|fast\|page>` | Save scroll speed preset (`0.5x`/`1x`/`2x`/`3x`/`Page` in fallback; `1`/`default`/`5`/`8`/`WHEEL_PAGESCROLL` lines via `SPI_SETWHEELSCROLLLINES`) and live-reload running instance. |
| `GXPINPUT.EXE /dir:<natural\|classic>` | Save fallback scroll direction and live-reload running instance. |
| `GXPINPUT.EXE /enable:<1\|0>` | Pause/resume fallback scrolling and live-reload running instance. |
| `GXPINPUT.EXE /hotkeys:<1\|0>` | Enable/disable global `Ctrl+Alt` shortcuts and live-reload running instance. |
| `GXPINPUT.EXE /reset` | Reset `GXPINPUT.INI` to defaults and restore boot-time OS mouse/wheel settings on running instance. |
| `GXPINPUT.EXE /ini:<file>` | Override `GXPINPUT.INI` path for isolated testing. |
| `GXPINPUT.EXE /exit` (or `/stop`) | Stop running helper cleanly and restore any overridden OS pointer/wheel settings. |
| `GXPINPUT.EXE /?` (or `/help`) | Show concise CLI usage (stdout/attached console, `/out:<file>`, or dialog if unredirected GUI). |

> On Windows 2000 Pro SP4 (`5.0.2195`), pass `/out:<file>` (or `/probe:<file>` / `/status:<file>`) or redirect stdout (`GXPINPUT.EXE /probe > PROBE.TXT`). On Windows XP Pro SP3 (`5.1.2600`), unredirected invocation from `cmd.exe` also prints directly to the parent console via dynamically resolved `AttachConsole`.

## Build, PE32 audit, and host E2E verification

Cross-build `../../build/GXPINPUT.EXE` and verify PE32 NT 5.0 ABI, strict Windows 2000 import allowlist, zero CRT, zero non-i486 opcodes, and zero port I/O instructions:

```sh
make -C drivers/input all verify
```

Build into a scratch output path without modifying `../../build/`:

```sh
make -C drivers/input OUT=/tmp/gxp-input/GXPINPUT.EXE all verify
```

Run the repeatable host-automated E2E verification suite (dual reproducible PE32 cross-builds + strict NT 5.0 PE audit + full simulated Windows 2000 Pro SP4 and Windows XP Pro SP3 desktop/bridge/CLI/failure-injection E2E compiled directly against `gxpinput.c` and `../../include/gxp.h`):

```sh
python3 -B drivers/input/run_e2e.py --work-dir /tmp/glassxp-input-e2e
```

This writes a verifiable JSON artifact at `/tmp/glassxp-input-e2e/e2e-evidence.json`.

## Repeatable guest replay (Windows 2000 Pro SP4 and Windows XP Pro SP3)

Run each OS target separately on disposable disk copies with internal Mac storage inaccessible. Record the GlassXP commit, Mu/AuroraCsm firmware revision, board, OS edition/build/SP, architecture (`x86`), `GXPINPUT.EXE` SHA-256, and whether input used physical MTP or host emulation.

### Windows 2000 Pro SP4 (`5.0.2195`, x86)

1. **Default native PS/2 wheel check (no double scroll)**:
   - Boot a disposable Windows 2000 Pro SP4 guest with `GlassXP` bridge loaded and default `i8042prt` (`EnableWheelDetection` default `2`).
   - Run `GXPINPUT.EXE /probe /out:C:\GXP\W2K_P0.TXT` and verify `OS_EDITION=WIN2000`, `OS_BUILD=2195`, `OS_SP_MAJOR=4`, `SM_MOUSEWHEELPRESENT=1`, `NATIVE_WHEEL=1`, `SCROLL_MODE=NATIVE_SUPPRESSED`, `DIAG_RESULT=PASS`.
   - Run `start /wait GXPINPUT.EXE /observe:20 /out:C:\GXP\W2K_OBS.TXT` (or redirect `GXPINPUT.EXE /observe:20 > C:\GXP\W2K_OBS.TXT`), then perform one-finger pointer motion, a two-finger tap/click (secondary click), a two-finger vertical scroll, and press `Tab`. Verify exit code `0` and `OBSERVE_RESULT=PASS`, `MOTION=1`, `SECONDARY_CLICK=1`, `WHEEL_GESTURE=1`, `TAB=1` with zero keys or coordinates recorded.
   - Start `GXPINPUT.EXE`, open a 100-line file in Notepad, confirm two-finger tap/click opens one context menu, two-finger scroll distance is identical with and without `GXPINPUT.EXE` (zero double scroll), and run `GXPINPUT.EXE /status:C:\GXP\W2K_S0.TXT` confirming `HELPER_RUNNING=1`, `INI_EXISTS=0`, `SCROLL_MODE=NATIVE_SUPPRESSED`.
2. **Forced 3-byte PS/2 fallback check**:
   - On a separate disposable snapshot, disable inbox PS/2 wheel detection (`HKLM\SYSTEM\CurrentControlSet\Services\i8042prt\Parameters\EnableWheelDetection = 0`, reboot).
   - Run `GXPINPUT.EXE /probe /out:C:\GXP\W2K_FB0.TXT` and verify `SM_MOUSEWHEELPRESENT=0`, `NT_I8042_WHEEL_DETECT=0`, `G9TP_VALID=1`, `G9TP_FALLBACK_BIT=1`, `SCROLL_MODE=FALLBACK_ACTIVE`.
   - Run `GXPINPUT.EXE /sample:20 /interval:100 /out:C:\GXP\W2K_SMP.TXT` while swiping two fingers vertically and verify monotonic non-zero signed deltas with zero read errors.
   - Start `GXPINPUT.EXE`, confirm two-finger vertical scrolling in Notepad (and test `/ptr:fast /scroll:medium /dir:classic`, reboot persistence, and `/reset` restoration).

### Windows XP Pro SP3 (`5.1.2600`, x86)

1. **Default native PS/2 wheel & console CLI check**:
   - Boot a disposable Windows XP Pro SP3 guest with `GlassXP` bridge loaded and default `i8042prt`.
   - From `cmd.exe`, run `GXPINPUT.EXE /probe` (verifying direct console output via dynamic `AttachConsole`) and `GXPINPUT.EXE /probe /out:C:\GXP\WXP_P0.TXT`. Verify `OS_EDITION=WINXP`, `OS_BUILD=2600`, `OS_SP_MAJOR=3`, `SM_MOUSEWHEELPRESENT=1`, `NATIVE_WHEEL=1`, `SCROLL_MODE=NATIVE_SUPPRESSED`, `DIAG_RESULT=PASS`.
   - From `cmd.exe`, run `start /wait GXPINPUT.EXE /observe:20 /out:C:\GXP\WXP_OBS.TXT` (or `GXPINPUT.EXE /observe:20 > C:\GXP\WXP_OBS.TXT`, or `start /wait GXPINPUT.EXE /observe:20` directly to the XP console), then perform one-finger pointer motion, a two-finger secondary click, a two-finger vertical scroll, and press `Tab`. Verify exit code `0` and `OBSERVE_RESULT=PASS`, `MOTION=1`, `SECONDARY_CLICK=1`, `WHEEL_GESTURE=1`, `TAB=1`.
   - Start `GXPINPUT.EXE`, confirm two-finger right-click and identical two-finger scroll distance in Notepad and Internet Explorer with and without `GXPINPUT.EXE` (zero double scroll).
2. **Forced 3-byte PS/2 fallback check**:
   - On a separate disposable snapshot with `i8042prt\Parameters\EnableWheelDetection = 0` (rebooted), verify `GXPINPUT.EXE /probe` reports `SM_MOUSEWHEELPRESENT=0`, `G9TP_VALID=1`, `G9TP_FALLBACK_BIT=1`, `SCROLL_MODE=FALLBACK_ACTIVE`, `GXPINPUT.EXE /sample:20` captures live deltas, and resident `GXPINPUT.EXE` scrolls Notepad and Internet Explorer smoothly with persistent `/ptr:`, `/scroll:`, `/dir:`, and clean `/reset` / `/exit`.

## Qualification limits

- **Verified locally**: Cross-compilation with `i686-w64-mingw32-gcc`, deterministic dual-build SHA-256 reproducibility, PE32 subsystem `5.0` / strict Windows 2000 import / zero-CRT / zero-port-IO / i486 ISA audit, and host-automated E2E desktop/bridge/CLI simulation across Windows 2000 Pro SP4 (`5.0.2195`) and Windows XP Pro SP3 (`5.1.2600`) profiles.
- The [hardware record](../../docs/j516c.md) distinguishes a valid firmware input record from verified interactions. Physical J516c MTP gestures, secondary click, scrolling and i8042prt wheel negotiation need testing in each desktop.
