# Offline NT5 OpenGL 3D FPS Benchmark (`GXPFPS.EXE`)

[`bench.c`](bench.c) builds a freestanding Win32 console benchmark
(`GXPFPS.EXE`) for Windows 2000 Pro SP4, XP Pro SP3 and XP Pro x64 SP2
under WOW64. Use disposable offline guests running the GlassXP graphics bridge
(`\\.\GlassXP`) and app-local OpenGL 1.1 stack in `C:\GXP\RENDER`.

It dynamically loads only `C:\GXP\RENDER\GXPGPU.DLL` and
`C:\GXP\RENDER\OPENGL32.DLL` (with zero fallback to system `OPENGL32.DLL` or
GDI32 OpenGL wrappers), requires a live `Apple M3 Max` renderer and a genuine
visible `320x240` WGL window, warms up, measures exactly **30** successful
textured rotating 3D depth-tested frames with `QueryPerformanceCounter`,
proves actual visible GDI pixel transfer on every frame via
`GXP_LAB_SWAP=1` + `"GlassXP.GameSwap.1"` (never creating
`"GlassXP.GameAck.1"`), confirms distinct expected pixel samples via
out-of-timing `glReadPixels`, cleans up deterministically, verifies no leaked
GPU bridge session, and exits `0` only on full pass.

In `/trace` mode the program writes `fpsbegin.STA` immediately before
starting the performance counter and `fpsend.STA` immediately after stopping
it. The firmware timestamps the two writes independently. Both files
must be absent before the run. These markers record timing boundaries.
The verifier requires a separate successful result.

For a fresh desktop build with `frame_clock`, use the interval between
the first and last accepted color clears, measured in firmware. There
are 29 intervals across these 30 frames. The verifier reports the rate
as `frame_fps`, all intervals in nanoseconds, their median and the slowest
period. Both marker writes and all firmware timestamp output occur outside
that interval. Each frame includes rendering, AGX reference comparison,
readback and Windows presentation before the next clear. This rate applies
only to this workload and rendering configuration.

For stages with `clock_pairs`, the guest reads `GetTickCount` and
`QueryPerformanceCounter` immediately before issuing the first and last
clear. Firmware records the accepted clears independently. Compare
`benchmark.clear_interval_ms` across those 29 intervals. Each error is
guest milliseconds minus firmware milliseconds. Dispatch latency and
Windows tick quantization can shift the endpoints. No marker is written
inside the timed loop.

For `read_clock`, firmware also records the first read request and the
last color word of each frame. The three values in `mean_frame_ms` cover
clear to first read, readback, and the final word to the next clear.
The first includes guest work and reference validation. The last includes
presentation and the next frame's setup. Neither isolates AGX execution.

After all benchmark, readback, teardown, and
post-exit bridge checks pass, `GXPFPS.EXE` also writes the measured elapsed
milliseconds using `CREATE_NEW` write-through status files under `C:\GXP\`
in the [`desktop.c`](desktop.c) `GXPN5V1` format. Each of `fps` (30 frames),
`qpc` and `tick` (29 intervals) has `hi`, `mid` and `lo` base-100 components.
Use a clean disk for every run. A stale component prevents a new result.

No binaries, media, credentials, network I/O, Ring-3 port I/O, input
injection, or raw host/guest strings are used or emitted.

## Failure modes documented prior to code

1. **Implicit CRT, `libgcc`, or stack-probe dependencies**:
   - Compiling with `-Os -march=i386 -ffreestanding -nostdlib` without
     `-fno-builtin` can synthesize `memset`/`memcpy`, `__chkstk_ms` (from
     stack frames `>= 4 KiB`), `__udivdi3`/`__umoddi3` (from 64-bit QPC
     division), or `__fixunssfsi` (from unsigned float conversions).
   - Mitigation: `volatile unsigned char *` byte helpers, static BSS buffers,
     signed-only float/int operations, and pure 32-bit `DWORD` shift-subtract
     64/96-bit QPC-to-millisecond arithmetic. Verified via `-nostdlib` link
     and `objdump -d` / symbol inspection.
2. **Non-i386 instructions, post-Win2000 imports, or malformed PE32 headers**:
   - Both Windows 2000 Pro SP4 (5.0) and Windows XP Pro SP3 (5.1) x86 must
     load the identical binary.
   - Mitigation: `-march=i386`, `subsystem console:5.0`, OS version `5.0`,
     zero timestamp, no `DYNAMIC_BASE`, no `NX_COMPAT`, non-zero writable
     `.data` anchor (`BaseOfData != 0`), and imports strictly limited to
     Windows 2000 SP4 / XP SP3 exports in `KERNEL32.dll`, `USER32.dll`, and
     `GDI32.dll`. Audited with [`../media/pe_audit.py`](../media/pe_audit.py).
3. **Silent fallback to system `OPENGL32.DLL` or GDI32 DLL pinning**:
   - Calling `GDI32!ChoosePixelFormat`, `SetPixelFormat`, `DescribePixelFormat`,
     or `SwapBuffers` from an executable located outside `C:\GXP\RENDER\` can
     cause `GDI32.dll` to `LoadLibrary("OPENGL32.DLL")` from
     `C:\WINNT\system32\`, mixing system GDI Generic with app-local WGL and
     pinning `OPENGL32.DLL` against `FreeLibrary`.
   - Mitigation: Verify regular files at `C:\GXP\RENDER\GXPGPU.DLL` and
     `C:\GXP\RENDER\OPENGL32.DLL`; reject pre-loaded modules; load both via
     `LoadLibraryExA(..., LOAD_WITH_ALTERED_SEARCH_PATH)` (`GXPGPU.DLL` first,
     then `OPENGL32.DLL`); call only app-local `wgl*` and `gl*` entrypoints
     resolved via `GetProcAddress`; verify exact paths via `GetModuleFileNameA`,
     `GetModuleHandleA`, and `CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid)`
     after load, after context creation, and after rendering.
4. **Software renderer, comparator adapter, or unavailable hardware passing**:
   - A software renderer (`GDI Generic`, `Microsoft`, `llvmpipe`), CPU
     comparator (`G9_COMPARATOR`), or inactive bridge (`GlassXP G9R1
     (unavailable)`) must never produce a passing benchmark.
   - Mitigation: Pre-flight `\\.\GlassXP` `GXP_IOCTL_INFO` (`GXP_CAP_GPU`) and
     `GXP_GPU_OP_PROBE` (`MAGIC_OK`, `HW_T6031`, not `COMPARATOR`, not
     `SESSION_OPEN`); reject `PFD_GENERIC_FORMAT`; require exact
     `GL_VENDOR == "GlassXP"`, exact `GL_RENDERER == "Apple M3 Max"`, and
     exact `g9_renderer() == "Apple M3 Max"`.
5. **Hidden, minimized, offscreen, or occluded window bypassing visible GDI transfer**:
   - In `GXPGPU.DLL`, `g9_present()` short-circuits occluded/hidden window DCs
     (`NULLREGION` / `!RectVisible`) to `GXP_GPU_OP_DRAIN` and still returns
     `TRUE`, and skips `note_display_transfer()` on memory DCs (`OBJ_MEMDC`).
   - Mitigation: Create a `WS_EX_TOPMOST | WS_VISIBLE` `320x240` client-area
     window at `(32, 32)` (fully inside even a `640x480` desktop), verify
     `IsWindowVisible`, `!IsIconic`, `GetClientRect == 320x240`,
     `GetObjectType(hdc) == OBJ_DC`, and GDI `GetClipBox` + `RectVisible`.
     Set `GXP_LAB_SWAP=1` before loading `GXPGPU.DLL`, create unique
     `"GlassXP.GameSwap.1"`, and after **every** `wglSwapBuffers(hdc)` assert
     `WaitForSingleObject(swap_sem, 0) == WAIT_OBJECT_0` (exact count 1) plus
     a second `WaitForSingleObject(swap_sem, 0) == WAIT_TIMEOUT` (no extra
     spurious tokens).
6. **Named kernel-object collisions and `GlassXP.GameAck.1` self-deadlock**:
   - `GXPGPU.DLL`'s `note_display_transfer()` opens `"GlassXP.GameAck.1"` if it
     exists and waits up to 5 seconds per frame for acknowledgement. Because
     `GXPFPS.EXE` calls `wglSwapBuffers` on its own thread, creating or
     colliding with `"GlassXP.GameAck.1"` would stall 5 seconds on every frame.
   - Mitigation: Never call `CreateEventA` for `"GlassXP.GameAck.1"`. Check
     via `OpenEventA(SYNCHRONIZE, FALSE, "GlassXP.GameAck.1")` that no
     colliding event exists (fail closed `rc=20` if opened or
     `ERROR_ACCESS_DENIED`). Create `"GlassXP.GameSwap.1"` with
     `CreateSemaphoreA` and fail closed (`rc=19`) on `ERROR_ALREADY_EXISTS`.
     In `/trace` mode, reject any existing timing marker or result component
     (`rc=13`) and create each file with `CREATE_NEW`.
7. **Broken depth buffer, broken texturing, or frozen/static framebuffer**:
   - Drawing only one convex cube with backface culling can pass even if the
     Z-buffer is broken; reading back a single pose cannot distinguish live
     3D rotation from a frozen buffer.
   - Mitigation: Every frame renders perspective 3D geometry (`glFrustum`) in
     reverse depth order: a near rotating textured cube (`z = -4.0`, drawn
     **first**) followed by a wider counter-rotating textured far 3D slab
     (`z = -7.0`, drawn **second**) plus two orbiting textured 3D pyramids.
     Outside the timed QPC window, verify **Pose A** (`0°`, pre-timing) and
     **Pose B** (`90°` cube / `180°` slab, post-timing) across 8 pixel probes
     covering background clear, all 4 near-cube texture quadrants (which
     fail if Z-rejection fails), and both far-slab wings. Require exact
     expected RGB within `±2` per channel and explicit cross-pose color
     change (`>= 80` RGB L1 delta on all 6 geometry probes).
8. **Timing contamination, QPC anomalies, or base-100 trace overflow**:
   - `glReadPixels`, stdout formatting, and file I/O inside the QPC window
     would distort measured frame rate; a frozen/backward QPC or `> 999999 ms`
     elapsed time would corrupt metrics or overflow the 3-file base-100 code.
   - Mitigation: Run warmup (3 frames including Pose A) before `t_start`;
     exclude all `glReadPixels`, stdout, and trace file writes from
     `[t_start, t_end]`; require `QueryPerformanceFrequency > 0` and
     `t_end > t_start`; enforce bounded timeouts (`180 s` timed loop, `240 s`
     overall); reject `ELAPSED_MS > 999999`.
9. **Leaked GPU session, pinned DLLs, dirty environment, or premature trace files**:
   - A failed teardown can leave `SESSION_OPEN` stuck in the bridge or leave
     `GXP_LAB_SWAP=1` in the environment; emitting trace files before full
     verification could report a timing value for a failed run.
   - Mitigation: Deterministic single cleanup path deletes GL textures,
     unbinds and deletes the WGL context, releases DC, destroys window,
     unregisters class, calls `FreeLibrary` on both DLLs (verifying neither
     remains loaded), restores/clears `GXP_LAB_SWAP`, closes the semaphore,
     restores `SetErrorMode`, and re-probes `\\.\GlassXP` for idle
     (`SESSION_OPEN == 0`). The three elapsed-time files are written **only** in `/trace` mode
     after every verification and post-teardown bridge check passes.

## Build command

```sh
i686-w64-mingw32-gcc -Os -march=i386 -Wall -Wextra -Werror -ffreestanding -nostdlib \
  -Wl,--entry,_entry,--subsystem,console:5.0,--major-os-version,5,--minor-os-version,0 \
  -Wl,--no-insert-timestamp,--disable-dynamicbase,--disable-nxcompat \
  -o build/GXPFPS.EXE tools/lab/bench.c -lkernel32 -luser32 -lgdi32
```

- Pure i386 freestanding PE32 (`subsystem 5.0`, OS version `5.0`, timestamp
  `0`, no `DYNAMIC_BASE`, no `NX_COMPAT`, non-zero `BaseOfData`).
- Imports only Windows 2000 SP4 / XP SP3 exports from `KERNEL32.dll`,
  `USER32.dll`, and `GDI32.dll` (zero CRT, zero `libgcc`, zero static
  `OPENGL32.DLL`, zero `ADVAPI32.DLL`, zero GDI32 pixel-format/swap imports).

## Staged guest prerequisites

Run on a clean, disposable offline guest with the GlassXP bridge
(`\\.\GlassXP`) started and idle. Use the [physical core workflow](../../docs/smp.md#sustained-load-and-gaming)
on XP x64. The bridge must match the kernel architecture. The benchmark
and its app-local DLLs stay Win32.

- `C:\GXP\RENDER\OPENGL32.DLL` — app-local GlassXP OpenGL 1.1 converter
- `C:\GXP\RENDER\GXPGPU.DLL` — app-local GlassXP NT5 GPU transport supporting
  `GXP_LAB_SWAP=1` + `"GlassXP.GameSwap.1"`
- `C:\GXP\` directory (required when invoked with `/trace`)

## Command-line interface

- `GXPFPS.EXE` runs the full benchmark and emits numeric-only stdout fields
  without writing any timing files.
- `GXPFPS.EXE /trace` adds the two firmware timing markers and, on full
  pass after clean teardown and idle bridge re-probe, writes the nine
  `fps`, `qpc` and `tick` components.
- Any other, duplicate, or malformed argument fails closed with `rc=11`.

## Workload & verification sequence

1. **OS, argument, trace-collision, and bridge pre-flight**:
   - Check the workstation edition, build, service pack and architecture
     through the shared OS check. Only the XP x64 client is eligible on NT 5.2.
   - In `/trace` mode, confirm `C:\GXP` is a directory. Require
     `fpsbegin.STA`, `fpsend.STA` and every combination of `fps`, `qpc`
     or `tick` with `hi.STA`, `mid.STA` or `lo.STA` to be absent.
   - Probe `\\.\GlassXP`: require `GXP_CAP_GPU`, `MAGIC_OK`, `HW_T6031`, not
     `COMPARATOR`, and not `SESSION_OPEN`, then close the handle.
2. **Swap semaphore, Ack collision check, and app-local dynamic load**:
   - Confirm `"GlassXP.GameAck.1"` does not already exist via `OpenEventA`
     (never created).
   - Create unique `"GlassXP.GameSwap.1"` via `CreateSemaphoreA` (fail closed
     on `ERROR_ALREADY_EXISTS`).
   - Set `GXP_LAB_SWAP=1`, verify neither `OPENGL32.DLL` nor `GXPGPU.DLL` is
     pre-loaded, load `C:\GXP\RENDER\GXPGPU.DLL` then
     `C:\GXP\RENDER\OPENGL32.DLL` with `LOAD_WITH_ALTERED_SEARCH_PATH`, verify
     exact loaded paths via `GetModuleFileNameA` and Toolhelp32, and resolve
     all WGL/GL 1.1/`g9_renderer` pointers dynamically.
3. **Visible `320x240` WGL window & hardware identity**:
   - Create a visible `WS_EX_TOPMOST` window with exact `320x240` client area,
     verify `OBJ_DC` visibility (`GetClipBox` / `RectVisible`), set a
     non-generic double-buffered RGBA 16-bit-depth pixel format via app-local
     `wgl*`, create and bind the WGL context, and require `GL_DOUBLEBUFFER == 1`,
     `GL_DEPTH_BITS >= 16`, `GL_VENDOR == "GlassXP"`, and
     `GL_RENDERER == g9_renderer() == "Apple M3 Max"`.
4. **3D scene, pre-timing Pose A readback, and warmup (3 frames)**:
   - Perspective frustum (`glFrustum(-1, 1, -0.75, 0.75, 1, 20)`), `GL_LESS`
     depth testing, `GL_BACK` CCW culling, and two `16x16` RGBA textures
     (`GL_NEAREST`, `GL_CLAMP`, `GL_REPLACE`):
     - Near rotating 3D cube (`z = -4.0`, 12 tris, drawn first, distinct UV
       rotations per face)
     - Far counter-rotating 3D slab (`z = -7.0`, 12 tris, drawn second so a
       broken Z-buffer overwrites the near cube center)
     - Two flanking rotating 3D pyramids (`y = ±2.2, z = -5.2`, 12 tris total)
   - Render Pose A (`0°, 0°, 0°`), `glFinish`, verify all 8 `glReadPixels`
     probes (`±2` per channel), swap visibly, and verify exact 1 release on
     `"GlassXP.GameSwap.1"`.
   - Execute 2 additional rotating warmup frames (`15°`, `30°`), each verified
     for zero GL errors and exact 1 visible swap signal.
5. **Timed 30-frame measurement (`QueryPerformanceCounter`)**:
   - Start `QueryPerformanceCounter`, render and present exactly **30**
     smoothly rotating frames (`angle_y = frame * 12°`, `angle_x = frame * 7°`,
     `back_angle = -frame * 6°`), checking `glFinish`, `glGetError == 0`,
     `wglSwapBuffers == TRUE`, exact 1 swap signal per frame, window health,
     and bounded `180 s` timeout.
   - Stop `QueryPerformanceCounter`, verify strictly positive delta, and
     compute rounded `ELAPSED_MS` in `1..999999` using pure 32-bit shift-subtract
     64/96-bit arithmetic.
6. **Post-timing Pose B readback & module re-check (outside timing)**:
   - Render Pose B (`90°, 0°, 180°`), `glFinish`, verify all 8 `glReadPixels`
     probes match Pose B's rotated colors (`±2`), confirm all 6 geometry
     samples genuinely changed from Pose A (`>= 80` RGB L1 delta each), swap
     visibly with swap-semaphore proof, and re-verify Toolhelp32 module paths.
7. **Deterministic cleanup, idle bridge re-probe, and optional `/trace` output**:
   - Delete textures, unbind and delete WGL context, release DC, destroy
     window, unregister class, `FreeLibrary` both DLLs (verifying unload),
     restore `GXP_LAB_SWAP`, close semaphore, restore error mode, and
     re-probe `\\.\GlassXP` (`SESSION_OPEN == 0`).
   - Only if `/trace` is active and every check passed, decompose `ELAPSED_MS`
     into base-100 unpadded `0..99` values:
     - `fpshi = ELAPSED_MS / 10000`
     - `fpsmid = (ELAPSED_MS / 100) % 100`
     - `fpslo = ELAPSED_MS % 100`
     and write `C:\GXP\fpshi.STA`, `C:\GXP\fpsmid.STA`, and `C:\GXP\fpslo.STA`
     with `CREATE_NEW | FILE_FLAG_WRITE_THROUGH` + `FlushFileBuffers`:
     ```text
     GXPN5V1 fpshi=<0..99>\r\n
     GXPN5V1 fpsmid=<0..99>\r\n
     GXPN5V1 fpslo=<0..99>\r\n
     ```
     Encode the two clear-to-clear values in milliseconds the same way,
     using `qpc` and `tick` as the file and record prefixes. Reject the
     entire result if any component is missing.

## Safe numeric-only stdout format

Every stdout line uses a static uppercase key and an unsigned decimal integer
value (`KEY=<u32>\r\n`), with zero raw strings, paths, or private data:

```text
RC=0
PASS=1
FRAMES=30
WARMUP=3
SWAPS=30
SAMPLES=16
ELAPSED_MS=12345
FPS_X100=243
TRACE=1
FPSHI=1
FPSMID=23
FPSLO=45
```

- `FPS_X100` is centi-FPS (`(FRAMES * 100000 + ELAPSED_MS / 2) / ELAPSED_MS`).
- `FPSHI`, `FPSMID`, and `FPSLO` are emitted when `PASS=1` and `TRACE=1`.
- On failure (`RC != 0`), `GXPFPS.EXE` emits `RC`, `PASS=0`, `FRAMES`, `SWAPS`,
  and `ELAPSED_MS`, writes no trace files, and exits with `RC`.

## Deterministic exit codes (`0` and `10..64`)

| `rc` | Symbol | Meaning |
| ---: | --- | --- |
| `0` | `RC_OK` | Full pass: live M3 Max, 30 timed frames, per-frame GDI swap proofs, distinct Pose A/B readbacks, clean teardown, idle bridge, and `/trace` files if requested. |
| `10` | `RC_BAD_OS` | Guest does not match a supported NT 5 client. |
| `11` | `RC_BAD_ARGS` | Unexpected, duplicate, or malformed CLI arguments. |
| `12` | `RC_NO_TRACE_DIR` | `/trace` requested, but `C:\GXP` is missing or not a directory. |
| `13` | `RC_TRACE_EXISTS` | A timing file already exists or its absence could not be confirmed. |
| `14` | `RC_NO_BRIDGE` | `\\.\GlassXP` could not be opened. |
| `15` | `RC_NO_GPU_CAP` | `GXP_IOCTL_INFO` invalid or `GXP_CAP_GPU` absent. |
| `16` | `RC_GPU_NOT_READY` | `GXP_GPU_OP_PROBE` failed, `COMPARATOR` active, or live T6031 not ready. |
| `17` | `RC_GPU_BUSY` | Pre-flight `GXP_GPU_OP_PROBE` reported `SESSION_OPEN`. |
| `18` | `RC_SEM_CREATE` | `CreateSemaphoreA(..., "GlassXP.GameSwap.1")` failed (`NULL`). |
| `19` | `RC_SEM_EXISTS` | `"GlassXP.GameSwap.1"` already existed (`ERROR_ALREADY_EXISTS`). |
| `20` | `RC_ACK_EXISTS` | `"GlassXP.GameAck.1"` already existed (collision rejected without creating it). |
| `21` | `RC_ENV_SET` | `SetEnvironmentVariableA("GXP_LAB_SWAP", "1")` failed. |
| `22` | `RC_NO_LOCAL_GPU` | `C:\GXP\RENDER\GXPGPU.DLL` missing or not a regular file. |
| `23` | `RC_NO_LOCAL_GL` | `C:\GXP\RENDER\OPENGL32.DLL` missing or not a regular file. |
| `24` | `RC_DLL_PRELOADED` | `OPENGL32.DLL` or `GXPGPU.DLL` was already loaded prior to explicit local load. |
| `25` | `RC_LOAD_GPU` | `LoadLibraryExA("C:\GXP\RENDER\GXPGPU.DLL", ...)` failed. |
| `26` | `RC_LOAD_GL` | `LoadLibraryExA("C:\GXP\RENDER\OPENGL32.DLL", ...)` failed. |
| `27` | `RC_WRONG_GPU_PATH` | Loaded `GXPGPU.DLL` path mismatch or foreign `GXPGPU.DLL` present. |
| `28` | `RC_WRONG_GL_PATH` | Loaded `OPENGL32.DLL` path mismatch or foreign `OPENGL32.DLL` present. |
| `29` | `RC_MISSING_EXPORTS` | Required WGL, GL 1.1, or `g9_renderer` export missing from local DLLs. |
| `30` | `RC_WINDOW` | Window class registration, `320x240` window creation, or `GetDC` failed. |
| `31` | `RC_WINDOW_HIDDEN` | Window invisible, minimized, wrong client rect, non-display DC, or occluded. |
| `32` | `RC_PIXEL_FORMAT` | App-local pixel format setup failed, wrong capabilities, or `PFD_GENERIC_FORMAT`. |
| `33` | `RC_WGL_CONTEXT` | App-local WGL context creation/binding failed or double-buffer/depth absent. |
| `34` | `RC_BAD_RENDERER` | `g9_renderer()` or `GL_RENDERER` was not exact `"Apple M3 Max"`. |
| `35` | `RC_BAD_VENDOR` | `GL_VENDOR` was not exact `"GlassXP"` or `GL_VERSION` was empty. |
| `40` | `RC_GL_ERROR` | Non-zero `glGetError()` observed during rendering or state setup. |
| `41` | `RC_READBACK_A` | Out-of-timing Pose A `glReadPixels` sample mismatch. |
| `42` | `RC_NO_SWAP_PROOF` | `"GlassXP.GameSwap.1"` was not signaled after `wglSwapBuffers`. |
| `43` | `RC_EXTRA_SWAP` | Unexpected extra token observed on `"GlassXP.GameSwap.1"`. |
| `44` | `RC_TIMEOUT` | Bounded timeout (`180 s` timed loop or `240 s` total) exceeded. |
| `45` | `RC_QPC_FAIL` | `QueryPerformanceFrequency` or `QueryPerformanceCounter` failed. |
| `46` | `RC_WINDOW_CLOSED` | Window was closed, hidden, or minimized during the benchmark. |
| `47` | `RC_SWAP_FAIL` | App-local `wglSwapBuffers` returned `FALSE`. |
| `48` | `RC_QPC_BAD_DELTA` | QPC end timestamp was not strictly greater than start timestamp. |
| `49` | `RC_ELAPSED_OVERFLOW` | Computed `ELAPSED_MS` exceeded `999999` ms. |
| `50` | `RC_READBACK_B` | Out-of-timing Pose B `glReadPixels` sample mismatch. |
| `51` | `RC_READBACK_STATIC` | Pose B samples did not change distinctly from Pose A samples. |
| `60` | `RC_CLEANUP_GL` | GL texture deletion or WGL unbind/delete failed. |
| `61` | `RC_CLEANUP_DLL` | `FreeLibrary` failed or app-local DLL remained loaded after unload. |
| `62` | `RC_GPU_LEAKED` | Post-teardown bridge probe failed or reported `SESSION_OPEN`. |
| `64` | `RC_TRACE_WRITE` | Failed to create, write, or flush a timing file. |
