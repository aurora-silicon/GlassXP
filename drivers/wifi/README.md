# GlassXP Wi-Fi Association, Signal Bars, and Tray (`GXPWIFI.EXE` + `wifi_kernel.c`)

Windows 2000 SP4 and Windows XP SP3 x86 guest Wi-Fi association client and
kernel backend for the AuroraCsm `G9WB` radio control bridge (ARM64 owns the
physical Broadcom radio; a separate NIC/IP driver owns Ethernet frames and
DHCP).

See [FAILURE_MODES.md](FAILURE_MODES.md) for the pre-implementation failure
mode analysis covering the kernel backend, typed IOCTL ABI, Ring-3 bridge
client, state machine, UI/tray, and packaging.

## Architecture

1. **Ring-3 GUI and tray (`GXPWIFI.EXE`)**:
   - Built from `gxpwifi.c`, `wifi_logic.c`, `bridge.c`, `tray.c`,
     `traytest.c`, and `radiotest.c` with `i686-w64-mingw32-gcc` (NT 5.0
     Windows GUI PE32, no CRT, strict Windows 2000 SP4 / XP SP3 imports).
   - Performs **zero ring-3 port I/O** and **zero physical memory reads**.
   - Opens `\\.\GlassXP` (`GXP_PATH`) with
     `CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)`
     and sends typed `METHOD_BUFFERED` requests via
     `DeviceIoControl(..., GXP_IOCTL_WIFI, ...)`.
   - Provides scan, WPA2 Personal join (8–63 printable ASCII passphrase),
     explicitly confirmed OPEN join, disconnect, bounded transient/recovery
     retries, four-bar signal rendering in both the network list and the
     notification area tray, `/tray` startup support, `/traytest` offline
     Explorer tray & picker self-test mode, and `/radiotest` supervised
     live-radio picker self-test mode.
2. **Ring-0 kernel backend (`wifi_kernel.c`, `wifi_kernel.h`, `wifi_abi.h`)**:
   - Includes `<ddk/ntddk.h>` and `../../include/gxp.h`.
   - Exports `NTSTATUS GxpWifi(PVOID buffer, ULONG input, ULONG output, PULONG written)`
     and `VOID GxpWifiClose(VOID)` for integration into the central GlassXP
     bridge driver.
   - Executes synchronously at `PASSIVE_LEVEL` under the bridge mutex for the
     single active Wi-Fi owner file object.
   - Central driver gates host signature, `G9WB` BIOS signature (`0x000FD070`),
     chip identity, and single-owner ownership; `wifi_kernel.c` additionally
     verifies the live `0x5040` port signature (`0x42573947` `"G9WB"`) before
     every hardware access.
   - Executes one short non-blocking operation per IOCTL (`PROBE`, `SEND`,
     `POLL`, `CANCEL`) with zero long kernel polling, zero dynamic pool
     allocations, zero external library dependencies, and `< 256` bytes of
     kernel stack.

## Typed IOCTL Contract (`wifi_abi.h`)

All requests pass `GXP_WIFI_REQ` (96 bytes, `version = 1`, `size = 96`,
`reserved = 0`) to `GXP_IOCTL_WIFI`:

| `cmd` | Purpose | Output Struct | Notes |
| --- | --- | --- | --- |
| `GXP_WIFI_CMD_PROBE` (1) | Verify live `0x5040` `G9WB` signature | `GXP_WIFI_BASIC_REPLY` (16 B) | Read-only check; reports `pending` (`0` or `1`). |
| `GXP_WIFI_CMD_SEND` (2) | Start one `G9WB` op (`4`..`7`) | `GXP_WIFI_SEND_REPLY` (16 B) | Validates op/row/generation/ASCII passphrase, wipes `SystemBuffer` and local word copies immediately, rejects overlapping sends with `STATUS_DEVICE_BUSY`. |
| `GXP_WIFI_CMD_POLL` (3) | Single non-blocking status/reply read | `GXP_WIFI_POLL_HEADER` (20 B) if pending, or `GXP_WIFI_POLL_REPLY` (6420 B) on `LIST`/`STATUS` | Single `IN32(0x5048)` check; streams `2048 + 256 + 4096` reply bytes directly into `METHOD_BUFFERED` output and forces trailing NULs. |
| `GXP_WIFI_CMD_CANCEL` (4) | Abort pending op and reset `G9WB` port | `GXP_WIFI_BASIC_REPLY` (16 B) | Used on 35 s Ring-3 timeout or stale pending reset without sending `OP_DISCONNECT`. |

`GxpWifiClose()` resets any pending `G9WB` host port state without issuing
`OP_DISCONNECT` (preserving an active wireless association when the picker
exits) and zeroes all kernel Wi-Fi state.

## Security and Zero-Secret Rules

- Passphrases are never logged, persisted to disk or registry, placed in window
  titles/tooltips/status lines, or retained in `wifi_logic.c`.
- `gxpwifi.c` overwrites and empties the masked EDIT box (`EM_EMPTYUNDOBUFFER`)
  on send, selection change, refresh, disconnect, hide, close, `WM_DESTROY`,
  and `WM_ENDSESSION`.
- `bridge.c` wipes `GXP_WIFI_REQ` immediately after `DeviceIoControl`.
- `wifi_kernel.c` wipes `SystemBuffer` and local DWORD packing registers on
  every path (success and failure).
- Recovery never downgrades WPA2 to an OPEN twin, never switches SSIDs, never
  caches WPA2 passphrases/PMKs, and fails closed on intentional disconnect or
  security drops (`roamed`, `bssid changed`, `mic error`, auth failure).

## Build, Verification, and Host Emulation Testing

From `drivers/wifi/` (or via `make -C drivers/wifi`):

```sh
make -C drivers/wifi all verify test
```

What each target proves (distinguished clearly from on-device guest runs):

- **`all` (cross-build)**: Builds `../../build/GXPWIFI.EXE` via
  `i686-w64-mingw32-gcc`.
- **`verify` (static PE32 + DDK verification)**:
  - Confirms `GXPWIFI.EXE` is `pei-i386` Windows GUI subsystem `5.0`, imports
    only `GDI32.dll`, `KERNEL32.dll`, `SHELL32.dll`, `USER32.dll` within a
    strict Windows 2000 SP4 allowlist (no CRT, no XP-only APIs, no ordinals),
    contains **zero Ring-3 `in`/`out`/`ins`/`outs` instructions**, and uses
    no SSE/MMX/CMOV instructions.
  - Cross-compiles `wifi_kernel.c` against MinGW-w64 `<ddk/ntddk.h>` and
    `../../include/gxp.h` under both `-std=c99` and `-std=gnu99`, verifying
    `_GxpWifi` / `_GxpWifiClose` exports and zero undefined external symbols.
- **`test` (host emulation E2E)**: Compiles and runs `e2e_host_test.c` with
  verbatim `wifi_kernel.c`, `bridge.c`, `wifi_logic.c`, and `radiotest.c` over
  a simulated `METHOD_BUFFERED` single-owner `DeviceIoControl` driver and
  faithful `G9WebIo.h` port emulator, writing a JSON evidence report to
  `$(TEST_DIR)/e2e-host-report.json`.

## Physical scope

Both [J516c guest boots](../../docs/j516c.md) completed a firmware scan,
matched the enrolled WPA2 profile, associated before guest startup and
exchanged DHCP over the internal radio. Firmware observed each guest
using its assigned address on a frame blocked by the lab filter. The
[one-boot lab check](../../tools/lab/README.md#supervised-j516c-radio-check)
keeps the profile outside Windows. In the later [live picker trials](../../docs/j516c.md#live-picker-results),
both Windows guests displayed signal bars, selected the already connected
entry in the scan and confirmed the connection after refresh. Switching
networks, disconnecting and reconnecting remain unverified.

## Offline Tray Self-Test (`GXPWIFI.EXE /traytest`)

For offline physical Windows 2000 SP4 and Windows XP SP3 desktop sessions,
`GXPWIFI.EXE /traytest` (also accepts `-traytest`, case-insensitive; no extra
arguments) exercises the real notification-area tray and picker lifecycle
without opening `\\.\GlassXP`, touching the radio, injecting fake networks or
RSSI readings, entering credentials, taking snapshots, or inspecting Explorer
process memory:

1. Verifies live visible Explorer (`Shell_TrayWnd` + `TrayNotifyWnd`) and
   single-instance exclusivity.
2. Creates the real hidden picker window (`GXPWifiPickerWnd` + all 13 child
   controls) and registers the notification icon via `Shell_NotifyIconA(NIM_ADD)`
   followed by `NIM_MODIFY` acknowledgement.
3. Exercises `WM_WIFI_ICON` (`WM_LBUTTONUP`) activation through the Win32
   message loop and `tray_message()`, verifying the picker opens, renders, and
   preserves honest offline fail-closed control state.
4. Updates picker status/hint text, exercises live window resize/relayout
   (`WM_SIZE`), and exercises two honest offline `Shell_NotifyIconA(NIM_MODIFY)`
   transitions (`WIFI_OFF` -> `WIFI_UNKNOWN` / `"Wi-Fi - Unavailable"`).
5. Dispatches the Close button (`WM_CLOSE` -> hide to tray), verifies the
   picker hides while the tray icon remains acknowledged, then destroys the
   window (`WM_DESTROY` -> `Shell_NotifyIconA(NIM_DELETE)`) and confirms
   Explorer rejects a post-delete `NIM_MODIFY` probe.

Returns exit code `0` on success or a small `1..63` failure code (see
[FAILURE_MODES.md](FAILURE_MODES.md) and `traytest.h`).

## Supervised Live-Radio Self-Test (`GXPWIFI.EXE /radiotest`)

For supervised Windows 2000 SP4 and Windows XP SP3 physical J516c runs where
firmware has already associated with the operator-approved saved network before
guest startup (`G9BootJoin`), `GXPWIFI.EXE /radiotest` (also accepts
`-radiotest`, case-insensitive; no extra arguments) verifies the real picker
tray/UI and live `GXP_IOCTL_WIFI` bridge without altering radio credentials:

1. **Zero-mutation and privacy invariants**:
   - Hard-blocks `WIFI_OP_JOIN`, `WIFI_OP_DISCONNECT`, `on_join_clicked()`,
     `on_disconnect_clicked()`, `MessageBoxA()`, and `TIMER_TICK` auto-recovery.
   - Never reads profiles, files, registry entries, or environment variables.
   - Never writes stdout/stderr, log files, registry keys, COM1 output, SSIDs,
     passphrases, addresses, or control dumps; communicates solely via small
     numeric exit codes `0..66` (strictly `0..99` for `GXPN5V1` /
     `GxpDesktopCheck`).
   - Scrubs all transient SSID, scan, and status buffers on exit.
2. **Real picker, tray, bridge, status, scan, and selection flow**:
   - Requires live visible Explorer (`Shell_TrayWnd` + `TrayNotifyWnd`) and
     single-instance exclusivity.
   - Creates the real hidden picker window (`GXPWifiPickerWnd` + 13 child
     controls), registers the real notification icon via
     `Shell_NotifyIconA(NIM_ADD)` + `NIM_MODIFY` acknowledgement, and opens
     `\\.\GlassXP` via `bridge_open()`.
   - Issues real async `OP_STATUS` (`GXP_WIFI_OP_STATUS`) via `TIMER_POLL` and
     requires an active **authenticated** link (`WPA2` or `WPA3`, valid
     negative RSSI `1..4` bars). Verifies actual tray bars (`tray_has_icon`,
     `tray_icon_matches`, `tray_current_level`, `tray_current_dbm`, exact
     SSID-free tooltip `"Wi-Fi - Connected (%d/4 bars, %d dBm)"`, and Explorer
     `NIM_MODIFY` ack) before opening the picker via `WM_WIFI_ICON`.
   - Issues one real `OP_SCAN` (`GXP_WIFI_OP_SCAN`) through the real Refresh
     button (`IDC_BTN_REFRESH`) with automatic connected-scan retries disabled,
     then waits `250 ms` and ALWAYS runs a mandatory post-scan `OP_STATUS` to
     verify the scan did not disrupt the active connection (exact same
     `(conn_sec, conn_ssid)` and valid live post-scan tray bars).
   - Selects ONLY the exact current authenticated `(conn_sec, conn_ssid)` row
     in the real `IDC_NETLIST` listbox (`LB_SETCURSEL` + `LBN_SELCHANGE` +
     `WM_DRAWITEM` repaint; rejects OPEN evil twins and other SSIDs), verifies
     passphrase stays empty, Join stays disabled, status remains `"Status: Connected..."`,
     and hint shows `"Connected to ..."`.
   - Dispatches `IDC_BTN_CLOSE` (`WM_CLOSE` -> hide to tray), verifies tray
     bars remain acknowledged, then destroys the window (`NIM_DELETE` +
     post-delete Explorer rejection probe + `bridge_close()` without
     `OP_DISCONNECT`) so `GXPCTL.EXE stop` can unload `GXP.SYS` cleanly.

### `/radiotest` Exit Code and Status Mapping (`0..66`)

| Code(s) | Meaning |
| --- | --- |
| `0` | Pass: connected authenticated link verified before & after scan, real scan listed and selected ONLY the current saved network, actual tray bars verified before & after scan, close-to-tray and teardown clean. |
| `1..7` | Startup/process/window errors: `1` invalid hooks/module, `2` bad args, `3` mutex create failed, `4` another picker instance already running, `5` `RegisterClassA` failed, `6` `CreateWindowExA` failed, `7` child control missing. |
| `10..12` | Explorer/visibility errors: `10` no visible `Shell_TrayWnd`, `11` no `TrayNotifyWnd`, `12` picker visible before activation. |
| `13..17` | `bridge_open()` failures: `13` driver missing (`NO_DRIVER`), `14` Wi-Fi slot in use (`IN_USE`), `15` access denied (`ACCESS_DENIED`), `16` `GXP_CAP_WIFI`/`G9WB` unavailable (`UNAVAILABLE`), `17` bridge I/O (`IO`). |
| `20..22` | Initial tray registration errors: `20` `CreateIcon(WIFI_UNKNOWN)` failed, `21` `NIM_ADD` failed, `22` Explorer `NIM_MODIFY` ack failed. |
| `23..29` | Initial `OP_STATUS` & pre-scan tray bar errors: `23` send failed, `24` timeout, `25` bridge I/O, `26` radio offline, `27` not connected, `28` not authenticated (`OPEN`/unsupported), `29` invalid/missing RSSI or actual tray bars/tooltip mismatch. |
| `30..36` | Tray activation & pre-scan UI errors: `30` `PostMessageA(WM_WIFI_ICON)` failed, `31` activation timeout, `32` picker not visible, `33` picker iconic, `34` geometry invalid, `35` child controls not visible, `36` pre-scan UI invariants failed. |
| `40` | **Scan while associated unsupported (distinct code)**: firmware explicitly reported associated scan unsupported (e.g., `"scan while associated unsupported"`, `"scan unsupported while connected"`, `"busy: associated"`) AND post-scan `OP_STATUS` verified connection & tray bars remained intact. |
| `41..44` | Firmware rejected/failed associated scan while connection & tray bars remained intact: `41` `"escan ioctl failed"`, `42` `"scan aborted"`, `43` `"scan timeout"` (0 results), `44` other scan error (`"scan failed"`, etc.). |
| `45` | `OP_SCAN` send failure, 35 s bridge poll timeout, or bridge I/O error while connection remained intact. |
| `46` | **Scan disrupted active connection**: post-scan `OP_STATUS` showed link loss, radio offline, security change, or SSID change after scan. |
| `47` | Post-scan `OP_STATUS` check itself failed to send/poll/complete. |
| `48..49` | `OP_SCAN` returned `POLL_LIST` with invalid `scan_gen <= 0` (`48`) or 0 networks (`49`) while connection remained intact. |
| `50..55` | Picker list selection & post-scan invariants: `50` `LB_GETCOUNT != net_count`, `51` current `(sec, ssid)` not found in scan list (OPEN twins rejected), `52` listbox selection/text verification failed, `53` post-selection UI invariants failed, `54` post-scan RSSI/tray bars mismatch, `55` mutation guard tripped. |
| `60..66` | Close-to-tray & teardown: `60` Close destroyed window, `61` Close left window visible, `62` tray icon lost on Close, `63` `DestroyWindow` failed, `64` `WM_QUIT` timeout, `65` `NIM_DELETE` failed, `66` ghost icon accepted by Explorer after delete. |

### Firmware Requirements for Supervised J516c `/radiotest`

- `GXP1` BIOS identity at `0x000FD080` must set `GXP_CAP_WIFI` (`4`), BIOS
  ROM `0x000FD070` must contain `0x42573947` (`"G9WB"`), and ports
  `0x5040..0x504C` must be bound to `WebSend`/`WebPoll` with `G9Service()`
  continuing to tick during guest execution.
- `G9BootJoin` must finish before guest start (`link=1 before guest`,
  `G9AutoDone = TRUE`, mailbox idle) and leave the profile buffer wiped.
- `OP_STATUS` (`op 6`) must verify live BSSID (`C_GET_BSSID`) and report
  `"connected <SEC> <-NN>dBm <SSID>"` with a strictly negative RSSI
  (`-127 <= rssi <= -1`); firmware should ignore `rssi == 0` from `C_GET_RSSI`
  (retaining the last valid negative RSSI or omitting the dBm token) so `0dBm`
  is never misparsed as part of the SSID.
- `OP_SCAN` (`op 4`) while associated: either complete `escan` without
  dropping the active association (`G9_CONTROL_RET_LIST`, `kind = 2`,
  incremented `generation`, including the current authenticated BSS) OR, if
  associated scanning is unsupported/disabled in firmware, return
  `G9_CONTROL_RET_STATUS` (`kind = 3`) with `"scan while associated unsupported"`
  without disturbing the active link (mapped to distinct exit code `40`;
  unmodified Broadcom `escan` rejections map to `41`/`42`/`43`).
- `GxpDesktopCheck` (`desktop_check.inc`) parses 1- and 2-digit codes `0..99`,
  so all `/radiotest` codes stay within `0..66`. Closing the bridge handle
  triggers `GxpWifiClose()` without `OP_DISCONNECT`, keeping the wireless link
  alive for the subsequent `GXPNET.EXE /target:pcnet` lease check and letting
  `GXPCTL.EXE stop` unload `GXP.SYS` cleanly.

## Guest Replay (Windows 2000 SP4 and Windows XP SP3 x86)

On-device guest runs require a paired AuroraCsm `G9WB` firmware build, the
central GlassXP bridge driver providing `\\.\GlassXP`, and the separate NIC/IP
driver on a disposable guest disk copy with physical storage inaccessible:

1. Record the GlassXP commit, firmware revision, machine/board, OS edition and
   build (`Windows 2000 SP4 5.0.2195` or `Windows XP SP3 5.1.2600` x86), and
   SHA-256 of `GXPWIFI.EXE` and the bridge `.sys`.
2. Start the GlassXP bridge driver and launch `GXPWIFI.EXE` (or
   `GXPWIFI.EXE /tray` from Startup).
3. Verify initial scan lists nearby networks with security labels, 4-bar signal
   graphics, and dBm readings; verify tray icon appears beside the clock and
   its tooltip never contains an SSID.
4. Join a synthetic/lab WPA2 network (8–63 ASCII passphrase), verify connected
   status persists across manual **Refresh**, verify tray bars track RSSI
   transitions (`-55`/`-67`/`-75` dBm thresholds), test **Close**/**Minimize**
   hiding to tray with passphrase cleared, and test **Disconnect**.
5. Test Explorer restart (`TaskbarCreated`) and confirm the tray icon returns;
   test launching a second `GXPWIFI.EXE` and confirm it raises the existing
   window without contending for `\\.\GlassXP`.
6. Confirm DHCP/IP connectivity separately with `ipconfig /all` via the NIC/IP
   driver.
