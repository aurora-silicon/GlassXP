# NT5 GLQuake lab launcher (`GXPGAME.EXE`)

[`game.c`](game.c) is a freestanding, no-CRT NT 5.0 / 5.1 / 5.2 (WOW64) x86
console launcher (`GXPGAME.EXE`) for disposable offline Windows 2000 Pro SP4
(5.0.2195 x86), Windows XP Pro SP3 (5.1.2600 x86), and Windows XP Pro x64
Edition SP2 (5.2.3790 AMD64 under WOW64) lab guests running the GlassXP bridge
driver.

It launches only an existing, unmodified 32-bit shareware `C:\Q\GLQUAKE.EXE`
with `C:\Q\ID1\PAK0.PAK` and app-local 32-bit `C:\Q\OPENGL32.DLL` +
`C:\Q\GXPGPU.DLL`, verifies exact OS/WOW64 identity, child WOW64 mode (on XP
x64 SP2), app-local module loading via Toolhelp32, fresh `QCONSOLE.LOG`
OpenGL/demo/level evidence, and `>= 3` real visible-window GDI presentations
signaled through the lab-only named semaphore `GlassXP.GameSwap.1` and
`GlassXP.GameAck.1` handshake, then exits the child cleanly and returns a
deterministic exit code (`0` on pass, `1..89` on failure).

No game files, WAD/PAK assets, or binaries are stored in Git. No Ring-3 port
I/O, code/input injection, screen capture, or logging of raw game/private data
is performed.

## Build command

```sh
i686-w64-mingw32-gcc -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
  -o build/GXPGAME.EXE tools/lab/game.c -lkernel32 -luser32
```

- Pure i386 freestanding PE32 (`subsystem 5.0`, OS version `5.0`, timestamp `0`,
  no `DYNAMIC_BASE`, no `NX_COMPAT`, non-zero `BaseOfData`).
- Statically imports only Windows 2000 SP4 baseline ANSI exports from
  `KERNEL32.dll` and `USER32.dll` (zero CRT, zero `libgcc`, zero `GDI32`, zero
  `ADVAPI32`, zero post-Win2000 static imports, zero `in`/`out` instructions).
  XP/WOW64-only probes (`GetNativeSystemInfo`, `IsWow64Process`) are resolved
  dynamically via `GetModuleHandleA` + `GetProcAddress` through
  [`include/gxp_os.h`](../../include/gxp_os.h).

## Staged guest prerequisites & caller expectations

Run only on a clean, fresh, disposable offline guest image with the GlassXP
graphics bridge (`\\.\GlassXP`) **already started and idle** by the parent
caller (for example, `GXPCTL.EXE start` using x86 `GXP.SYS` on Win2000/XP SP3
or native AMD64 `GXP.SYS` on XP Pro x64 SP2, followed by `GXPCTL.EXE stop`
after the launcher returns, as in [`SMOKE.CMD`](SMOKE.CMD) and
[`x64play.cmd`](x64play.cmd)):

- `C:\Q\GLQUAKE.EXE` — unmodified 32-bit shareware GLQuake binary
- `C:\Q\ID1\PAK0.PAK` — verified local shareware media with demos 1, 2 and 3
- `C:\Q\OPENGL32.DLL` — app-local 32-bit GlassXP OpenGL 1.1 converter
- `C:\Q\GXPGPU.DLL` — app-local 32-bit GlassXP NT5 GPU transport (instrumented
  for lab-only swap signaling when `GXP_LAB_SWAP=1`; speaks fixed-width
  `METHOD_BUFFERED` IOCTLs to both x86 and AMD64 `GXP.SYS`)

On Windows XP Pro x64 SP2, `GXPGAME.EXE`, `GLQUAKE.EXE`, `OPENGL32.DLL`, and
`GXPGPU.DLL` all run as 32-bit WOW64 binaries; because `C:\Q` is outside
`%SystemRoot%\System32` and `OPENGL32.DLL` is not a KnownDLL, WOW64 filesystem
redirection does not interfere with app-local loading from `C:\Q`.

### Commands

```bat
GXPGAME.EXE
GXPGAME.EXE /demo1
GXPGAME.EXE /demo2
GXPGAME.EXE /demo3
```

- Default is `/demo1` when invoked with no arguments.
- Requires an interactive desktop session (`WinSta0\Default`), prestarted and
  idle `\\.\GlassXP` backed by live T6031 hardware (no comparator, no bypass),
  and no pre-existing `GlassXP.GameSwap.1` or `GlassXP.GameAck.1` kernel
  objects.
- Restores the caller's working directory (e.g., `C:\GXP`) on every exit path.

For an XP x64 affinity comparison, add `--game-bsp` to the physical
[staging command](../../docs/smp.md#sustained-load-and-gaming). It sets
`GXP_LAB_BSP=1` in the private startup script. Only the WOW64 launcher
uses it. The launcher restricts itself to Windows CPU 0, checks the
process mask and CPUID initial APIC ID, then verifies the game inherited
that mask. The boot processor is a performance core on this profile.
The CPU exercise and earlier graphics tests retain normal scheduling.

## Launch & verification flow

1. **OS, WOW64, argument, and bridge pre-flight**:
   - Calls `gxp_os_query()` + `gxp_os_is_supported_exact()` from
     [`include/gxp_os.h`](../../include/gxp_os.h), accepting only Windows 2000
     Pro SP4 (`5.0.2195` x86), Windows XP Pro SP3 (`5.1.2600` x86), or Windows
     XP Pro x64 Edition SP2 (`5.2.3790` SP2, `VER_NT_WORKSTATION`, native
     `AMD64`, running this 32-bit launcher under WOW64). Explicitly rejects
     Windows Server 2003 (`VER_NT_SERVER` / `VER_NT_DOMAIN_CONTROLLER`), XP
     64-Bit IA64, earlier service packs, compatibility-shimmed mismatches, and
     non-NT5 OSes (`rc=10`).
   - Rejects any unexpected CLI arguments. The launcher accepts only `/demo1`
     (default), `/demo2` or `/demo3`. These select fixed commands. No user text
     reaches the child.
   - Opens `\\.\GlassXP` briefly to verify `GXP_IOCTL_INFO` (`GXP_CAP_GPU`) and
     `GXP_GPU_OP_PROBE` (`MAGIC_OK`, `HW_T6031`, not `COMPARATOR`, and no
     already-open `SESSION_OPEN`), then closes the handle before launching the
     child.
2. **Staging & fresh-log pre-flight**:
   - Verifies regular files at `C:\Q\GLQUAKE.EXE`, `C:\Q\ID1\PAK0.PAK`,
     `C:\Q\OPENGL32.DLL`, and `C:\Q\GXPGPU.DLL`.
   - Deletes any pre-existing `C:\Q\ID1\QCONSOLE.LOG` and `C:\Q\QCONSOLE.LOG`,
     failing closed if a stale log cannot be removed.
   - Changes working directory to `C:\Q` (saved and always restored on exit).
3. **Frame synchronization and child-only environment variable**
   - Calls `CreateSemaphoreA(NULL, 0, 0x7fffffff, "GlassXP.GameSwap.1")` before
     launching the child and fails closed (`rc=23`) if `GetLastError() ==
     ERROR_ALREADY_EXISTS`.
   - Creates a private lab event named `GlassXP.GameAck.1` with automatic
     reset and the same collision check. After a successful visible blit,
     the opt-in renderer signals the semaphore and waits up to five
     seconds for acknowledgement. The launcher waits on the process and
     semaphore together. It acknowledges each frame after checking the
     evidence. This keeps the child from entering another long render
     during the final module check. The lab timing includes this handshake.
   - Calls `SetEnvironmentVariableA("GXP_LAB_SWAP", "1")` immediately before
     `CreateProcessA` and immediately clears/restores `GXP_LAB_SWAP` in
     `GXPGAME.EXE` right after `CreateProcessA` returns so the variable is
     passed solely to the child.
4. **Fixed child launch**:
   - Invokes `CreateProcessA("C:\\Q\\GLQUAKE.EXE", ...)` with
     `bInheritHandles=FALSE`, `STARTF_USESHOWWINDOW` + `SW_SHOWNORMAL`, and:
     ```text
     C:\Q\GLQUAKE.EXE -window -gamma 0.5 -nosound -nocdaudio -noipx -noudp -nomouse -nojoy -width 320 -height 240 -condebug +gl_max_size 256 +gl_texturemode GL_NEAREST +playdemo demo1 +wait +wait +wait +wait +wait +wait +toggleconsole +quit
     ```
5. **Live verification**

   Native i386 guests have 150 seconds for startup and play combined.
   On XP x64 under WOW64, the launcher allows up to 450 seconds for
   startup and starts a fresh 180-second gameplay deadline only when
   the window, modules and level log all pass. Shutdown is bounded separately.

   - **App-local modules (Toolhelp32 + WOW64 child check)**: On XP x64 SP2
     WOW64, confirms the launched child is also a 32-bit WOW64 process via
     dynamically resolved `IsWow64Process(pi.hProcess, ...)`. Polls
     `CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid)` (with a WOW64-only
     `TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32` fallback if needed, never passed
     on native Win2000/XP x86) + `Module32First`/`Module32Next` (requiring a
     non-empty module list, retrying transient `ERROR_BAD_LENGTH` /
     `ERROR_PARTIAL_COPY` races, and stripping optional NT5 `\??\` / `\\?\`
     prefixes) to confirm `C:\Q\GLQUAKE.EXE`, `C:\Q\OPENGL32.DLL`, and
     `C:\Q\GXPGPU.DLL` are loaded and fails fast if any `OPENGL32.DLL` (such as
     `SysWOW64\OPENGL32.DLL` or `system32\OPENGL32.DLL`) or `GXPGPU.DLL` is
     loaded from outside `C:\Q\`.
   - **Visible game window**: Confirms a visible non-dialog child window owned
     by `pi.dwProcessId` with a client rect `>= 320x240`.
   - **Fresh `QCONSOLE.LOG` evidence**: Reads complete newline-terminated lines
     in memory (`FILE_SHARE_READ | FILE_SHARE_WRITE`, 4 KiB chunks, 4 MiB cap,
     zero raw text emitted) to confirm:
     - `GL_VENDOR: GlassXP` (fails fast on any other vendor)
     - `GL_RENDERER:` non-empty and not `GDI Generic`, `Microsoft`, or
       `unavailable` (fails fast otherwise)
     - The selected demo start line (fails fast on `ERROR: couldn't open`,
       `Host_Error:`, or `Sys_Error:`)
     - An exact level title matching the selected demo after its start line.
       The three recordings use E1M3, E1M4 and E1M6. A banner or unrelated
       text can no longer substitute for the correct level.
   - **Real presentations after gameplay evidence**: Drains any pre-gameplay
     startup/console semaphore releases while waiting for all four criteria
     above (`gameplay_ready`). Once `gameplay_ready` is reached, drains prior
     counts and requires `>= 3` new releases on `GlassXP.GameSwap.1` (with a
     short `1.5 s` dwell, waived only in the last ten seconds on native
     i386) plus a final Toolhelp32 module re-check.
   - The [XP x64 lab script](x64play.cmd) sets `GXP_LAB_PLAY=1`.
     The launcher creates `C:\GXP\PLAY0.STA` at readiness and
     `PLAY1.STA` through `PLAY3.STA` before acknowledging the first three
     subsequent presentations. Each is a new, flushed file. Firmware
     timestamps the writes using one physical clock. The two observed
     intervals include the handshake and disk writes. They measure
     progress through this short section only.
6. **Clean child-only shutdown & post-exit checks**:
   - The command line queues six engine waits and requests a normal
     console exit. After gameplay is confirmed the launcher continues
     acknowledging transfers for up to 90 seconds while waiting for the
     child to exit. The waits themselves are never counted as frames.
   - If the child is still running, sends an asynchronous `WM_CLOSE` directly to the game's visible
     window after rechecking the process ID. Confirms only the launched
     child's `Confirm Exit` dialog with both Yes and No buttons.
     Allows another 15 seconds for the window to close.
     With GPU comparison enabled the next frame can take many seconds.
     If there is no matching window or notification fails, the launcher
     posts `WM_QUIT` to the child's main thread.
   - Falls back to `TerminateProcess(pi.hProcess, 1)` (`5 s` wait) strictly on
     the launched child handle if shutdown hangs, failing closed (`rc=60`/`61`).
   - Restores `SetErrorMode`, working directory, `ClipCursor(NULL)`, and
     display mode (only if altered or after a forced kill), closes all handles,
     and re-probes `\\.\GlassXP` to confirm no leaked `SESSION_OPEN`.

## Allowlisted stdout format

`GXPGAME.EXE` emits only static ASCII keys and bounded unsigned decimal
integers (zero raw log text, paths, titles, or private data):

```text
GXPGAME start
GXPGAME stage=ready elapsed=<sec> swaps_pre=<u32>
GXPGAME stage=swaps elapsed=<sec> swaps=<u32>
GXPGAME stop=<self|quit|close|killed> child_rc=<u32>
GXPGAME result=<pass|fail> reason=<token> rc=<0..89> elapsed=<sec> swaps=<u32>
```

## Deterministic exit codes (`0` and `1..89`)

| `rc` | Reason token | Meaning |
| ---: | --- | --- |
| `0` | `pass` | Local modules, visible window, fresh log GL/demo/level evidence, `>= 3` real post-gameplay swaps, clean `child_rc=0` exit, and idle post-exit GPU bridge verified. |
| `10` | `os` | Guest OS is not Windows 2000 Pro SP4 x86, Windows XP Pro SP3 x86, or Windows XP Pro x64 SP2 AMD64 under WOW64 (rejects Server 2003, IA64, earlier SPs, and non-NT5). |
| `11` | `bad_args` | Unexpected CLI arguments supplied. |
| `12` | `no_bridge` | `\\.\GlassXP` could not be opened. |
| `13` | `no_gpu_cap` | `GXP_IOCTL_INFO` invalid or `GXP_CAP_GPU` absent. |
| `14` | `gpu_not_ready` | `GXP_GPU_OP_PROBE` failed, comparator active, or live T6031 adapter not ready. |
| `15` | `gpu_busy` | Bridge already reported `GXP_GPU_PROBE_SESSION_OPEN` before launch. |
| `16` | `no_exe` | `C:\Q\GLQUAKE.EXE` missing or not a file. |
| `17` | `no_pak` | `C:\Q\ID1\PAK0.PAK` missing or not a file. |
| `18` | `no_local_gl` | `C:\Q\OPENGL32.DLL` missing or not a file. |
| `19` | `no_local_gpu` | `C:\Q\GXPGPU.DLL` missing or not a file. |
| `20` | `stale_log` | Existing `QCONSOLE.LOG` could not be deleted before launch. |
| `21` | `chdir` | `SetCurrentDirectoryA("C:\Q")` failed. |
| `22` | `sem_create` | `CreateSemaphoreA(..., "GlassXP.GameSwap.1")` failed (`NULL`). |
| `23` | `sem_exists` | `"GlassXP.GameSwap.1"` already existed (`ERROR_ALREADY_EXISTS`); refused non-unique semaphore. |
| `24` | `env_set` | `SetEnvironmentVariableA("GXP_LAB_SWAP", "1")` failed. |
| `25` | `spawn` | `CreateProcessA("C:\Q\GLQUAKE.EXE", ...)` failed. |
| `26` | `game_affinity` | The requested boot processor could not be selected or its mask was not inherited. |
| `30` | `early_exit_zero` | Child exited with code `0` before gameplay evidence and `>= 3` swaps completed. |
| `31` | `early_exit_err` | Child crashed or exited non-zero before completion. |
| `32` | `dialog` | Child displayed a persistent (`>= 3 s`) modal `#32770` error dialog (`IDOK`, no `IDYES`); child stopped. |
| `33` | `wrong_gl_path` | Toolhelp32 observed an `OPENGL32.DLL` loaded from outside `C:\Q\`. |
| `34` | `wrong_gpu_path` | Toolhelp32 observed a `GXPGPU.DLL` loaded from outside `C:\Q\`. |
| `35` | `wrong_gl_vendor` | Fresh `QCONSOLE.LOG` reported `GL_VENDOR:` other than `GlassXP`. |
| `36` | `bad_renderer` | Fresh `QCONSOLE.LOG` reported an empty, `GDI Generic`, `Microsoft`, or `unavailable` `GL_RENDERER:`. |
| `37` | `demo_open_err` | Fresh `QCONSOLE.LOG` reported `ERROR: couldn't open`. |
| `38` | `game_log_err` | Fresh `QCONSOLE.LOG` reported `Host_Error:` or `Sys_Error:`. |
| `40` | `missing_gl_mod` | Startup timed out without Toolhelp32 confirming `C:\Q\OPENGL32.DLL`. |
| `41` | `missing_gpu_mod` | Startup timed out without Toolhelp32 confirming `C:\Q\GXPGPU.DLL`. |
| `42` | `missing_exe_mod` | Startup timed out without Toolhelp32 confirming `C:\Q\GLQUAKE.EXE` (or snapshot failed / child was not WOW64 on XP x64). |
| `43` | `no_window` | Startup timed out without a visible non-dialog child window (`>= 320x240` client rect). |
| `44` | `no_log` | Startup timed out with no fresh `QCONSOLE.LOG` created. |
| `45` | `empty_log` | Startup timed out with an empty `QCONSOLE.LOG`. |
| `46` | `no_gl_log` | Startup timed out without fresh `QCONSOLE.LOG` confirming `GL_VENDOR: GlassXP` and live `GL_RENDERER:`. |
| `47` | `no_demo_log` | Startup timed out without the requested demo start line in fresh `QCONSOLE.LOG`. |
| `48` | `no_level_log` | Startup timed out without the selected demo’s exact level title in fresh `QCONSOLE.LOG`. |
| `50` | `no_presentations` | Credible gameplay evidence verified, but **0** visible-window presentations were signaled on `GlassXP.GameSwap.1`. |
| `51` | `few_presentations` | Credible gameplay evidence verified, but only **1–2** visible-window presentations were signaled (`< 3` required). |
| `52` | `play_marker_failed` | A requested WOW64 readiness or presentation marker could not be created and flushed. |
| `60` | `forced_kill` | Gameplay and `>= 3` swaps passed, but child failed to exit within shutdown grace and required `TerminateProcess`. |
| `61` | `kill_timeout` | Child did not terminate within 5 s after `TerminateProcess`. |
| `62` | `child_nonzero` | Gameplay and `>= 3` swaps passed, but child exited with a non-zero exit code. |
| `63` | `gpu_leaked` | After clean child exit, `GXP_GPU_OP_PROBE` still reported `SESSION_OPEN` or bridge unreachable. |

## Failure modes documented prior to isolated testing

1. **Implicit CRT / `libgcc` / `__chkstk_ms` emission**: `-Os -ffreestanding -nostdlib`
   without `-fno-builtin` can turn plain loops or large stack arrays into
   `memset`/`memcpy`/`__chkstk_ms`. Handled via `volatile unsigned char *`
   helpers, static BSS buffers, and 32-bit `DWORD` arithmetic only.
2. **Non-i386 instructions, Ring-3 port I/O, or post-Win2000 imports**: Must
   target Windows 2000 SP4 as ABI floor (`-march=i386`, subsystem `5.0`).
   Audited via `objdump -p/-d` and `tools/media/pe_audit.py`.
3. **Stale `QCONSOLE.LOG` false pass**: Quake appends to `QCONSOLE.LOG`. Both
   `C:\Q\ID1\QCONSOLE.LOG` and `C:\Q\QCONSOLE.LOG` are deleted pre-launch,
   failing closed (`rc=20`) if removal fails.
4. **Silent fallback to system `OPENGL32.DLL` (`System32` or `SysWOW64`) or split DLL load**:
   Verified via Toolhelp32 full paths (normalizing NT5 `\??\` / `\\?\` prefixes)
   plus `GL_VENDOR: GlassXP` and non-software/non-unavailable `GL_RENDERER:`
   checks; fails fast (`rc=33..36`) if any `OPENGL32.DLL` or `GXPGPU.DLL` loads
   outside `C:\Q\`.
5. **Transient Toolhelp32 failures during child loader / WOW64 initialization**:
   `CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid)` can transiently fail with
   `ERROR_BAD_LENGTH` during DLL loading or `ERROR_PARTIAL_COPY` / an empty
   module list while WOW64 initializes the child's 32-bit `PEB32->Ldr`; retried
   with bounded delays (2 tries per poll tick, up to 10 tries during final
   verification) without clobbering prior verified state, and on XP x64 WOW64
   falls back to `TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32` only when needed
   (never passed on native Win2000/XP x86). Child WOW64 identity is also checked
   immediately after spawn via `IsWow64Process`.
6. **Pre-gameplay swaps counted as gameplay presentations**: Startup/console
   `wglSwapBuffers` calls before the demo enters its map are drained into
   `pre_swaps` and discarded when `gameplay_ready` flips `0 -> 1`; `>= 3` new
   releases on `GlassXP.GameSwap.1` are required strictly after gameplay
   evidence, returning `rc=50` (0 swaps) or `rc=51` (1–2 swaps) when missing.
7. **Stale/colliding swap semaphore or leaked `GXP_LAB_SWAP` env var**:
   `ERROR_ALREADY_EXISTS` on `CreateSemaphoreA` fails closed (`rc=23`);
   `GXP_LAB_SWAP=1` is cleared/restored immediately after `CreateProcessA`.
8. **Hidden window inherited from service/batch caller**: `STARTUPINFOA` sets
   `STARTF_USESHOWWINDOW` + `SW_SHOWNORMAL` so `GLQUAKE.EXE` always creates a
   visible window even when invoked under a hidden console or `GXPDESK.EXE`.
9. **Normal missing-cfg warnings vs missing demo**: `couldn't exec config.cfg`
   and `couldn't exec autoexec.cfg` are ignored; only `ERROR: couldn't open`
   triggers `rc=37`.
10. **Half-written log lines & 4 KiB chunk boundary splits**: Streaming 4 KiB
    reads into a 512-byte line buffer with `FILE_SHARE_READ | FILE_SHARE_WRITE`
    and a 4 MiB ceiling; live scans require `\r`/`\n` termination, allowing EOF
    lines only after process exit.
11. **Slow startup or stalled play**. The original 150-second deadline
    expired with only one or two presentations on XP x64. Separate
    deadlines keep startup from using the gameplay allowance. Persistent
    modal `#32770` error dialogs still fail after 3 seconds (`rc=32`).
12. **GLQuake exit and cleanup**. The launcher verifies the game window
    and dialog before requesting a normal close. A forced kill or nonzero
    child exit always fails the run.
13. **Leaked GPU bridge session**: Pre-flight and post-exit `GXP_GPU_OP_PROBE`
    checks ensure no pre-existing (`rc=15`) or leaked (`rc=63`) GPU session.
14. **NT 5.2 Server 2003 / IA64 / compat-shim false acceptance**: Checking only
    `dwMajorVersion == 5 && dwMinorVersion <= 2` would falsely admit Windows
    Server 2003, XP 64-Bit IA64, or an unverified SP. Handled via
    `gxp_os_query()` + `gxp_os_is_supported_exact()` (`OSVERSIONINFOEXA`
    `VER_NT_WORKSTATION`, build `3790`, `SP2`, dynamically resolved
    `GetNativeSystemInfo` == `AMD64`, and `IsWow64Process` == `TRUE`), while
    preserving exact Win2000 SP4 and XP SP3 x86 gating and zero post-Win2000
    static imports.
