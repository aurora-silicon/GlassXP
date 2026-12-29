# GlassXP NT5 Graphics Transport & Opt-In App-Local Acceleration

Windows 2000 Pro SP4 (`NT 5.0`) and Windows XP Pro SP3 (`NT 5.1`) x86 kernel
G9R1 transport backend, Ring-3 IOCTL transport DLL, opt-in app-local OpenGL 1.1
and DirectDraw/Direct3D 7 DLLs (built standalone against the local
[`core/`](core/PROVENANCE.md) tree), standalone GPU probe, and verification
tools.

See [`FAILURE-MODES.md`](FAILURE-MODES.md) for the pre-implementation
failure-mode analysis.

## Architecture

- **Kernel G9R1 Bounded Whitelist Backend ([`gpu_kernel.c`](gpu_kernel.c), [`gpu_kernel.h`](gpu_kernel.h))**:
  - Exports `NTSTATUS GxpGpu(PVOID buffer, ULONG input, ULONG output, PULONG written)`
    and `VOID GxpGpuClose(VOID)` for integration into the GlassXP bridge driver.
  - Runs synchronously at `PASSIVE_LEVEL` under the bridge driver's mutex for
    `METHOD_BUFFERED` `GXP_IOCTL_GPU` requests with a single GPU owner file per
    active session.
  - Host signature and chip/board admission are checked centrally by the bridge
    driver (`../../include/gxp.h`). `gpu_kernel.c` independently verifies the
    live G9R1 hardware adapter (`G9_BASE == G9_MAGIC` and
    `G9_ADAPTER == G9_T6031`) before admitting any session or mutating command.
    Absent devices (`0xFFFFFFFF`), inactive AGX (`0`), and non-hardware
    reference/CPU comparators (`G9_COMPARATOR`) are rejected fail-closed with
    zero port writes and zero silent fallback.
  - Accesses ONLY the five hardcoded 32-bit G9R1 ports (`0x50a0..0x50b0`) via
    standard Windows 2000/XP `HAL.dll` routines (`READ_PORT_ULONG`,
    `WRITE_PORT_ULONG`, `READ_PORT_BUFFER_ULONG`, `WRITE_PORT_BUFFER_ULONG`).
    Zero user-selected ports/addresses, zero guest pointers, zero dynamic kernel
    pool allocations, and zero x87/MMX/SSE instructions in Ring-0.
  - Uploads and geometry are bounded to 64 KiB of payload. A bridge with
    `GXP_GPU_CAP_LARGE_READ` accepts pixel reads of up to 512 KiB. A
    320×240 image then fits in one read. The client falls back to 64 KiB
    for older bridges or a rejected large request. The kernel still checks
    the surface bounds and available buffer length on every request.
  - **Bridge driver link note**: compiling `gpu_kernel.c` requires MinGW's DDK
    include path (`-I<sysroot>/include/ddk` so `<ddk/ntddk.h>` resolves
    `<wdm.h>`) and linking the `.sys` driver with `-lhal` in addition to
    `-lntoskrnl`. Both `drivers/bridge/Makefile` and `tools/x64.mk` include
    the local `drivers/graphics/core/` headers directly with no external
    repository dependency.

- **Typed Kernel/User IOCTL ABI ([`gxp_gpu_abi.h`](gxp_gpu_abi.h))**:
  - Versioned `GXP_GPU_REQ_HDR` (`version = 1`, `op = GXP_GPU_OP_*`,
    `flags = 0`, `reserved = 0`) covering:
    `PROBE`, `OPEN`, `CLOSE`, `CLEAR`, `Z_CLEAR`, `DRAW`, `DRAW_EX`, `DRAW_FX`,
    `UPLOAD_BEGIN`, `UPLOAD_CHUNK`, `UPLOAD_ABORT`, `BIND_TEXTURE`,
    `TEXTURE_INLINE`, `RECT_FILL`, `RECT_COPY`, `RECT_COPY_INLINE`,
    `READ_PIXELS`, `SHOW`, `DRAIN`, `GEOMETRY` and `DRAW_BATCH`.
  - When the open response includes `GXP_GPU_CAP_BATCH`, the client can
    send up to 60 ordered triangle records through a single buffered
    request. The driver checks each record and the exact payload length
    before submitting any draw. Presentation and state changes preserve
    draw order. Older bridges retain single-draw requests.

- **User-Mode NT5 Transport DLL ([`gxp_gpu_client.c`](gxp_gpu_client.c), [`gxpgpu.def`](gxpgpu.def) -> `../../build/graphics/GXPGPU.DLL`)**:
  - Implements 100% of the local `core/g9xgpu.h` C ABI
    (exact 18-symbol export parity checked against `core/g9xgpu.def`) strictly via
    `CreateFileA(GXP_PATH, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)`
    and `DeviceIoControl(..., GXP_IOCTL_GPU, ...)`.
  - Zero user-mode port I/O instructions, zero physical memory reads, zero CRT.
  - After three scalar reads without a color change, the next read requests
    the surface in bounded chunks and caches it for subsequent reads and
    presentation. Drawing invalidates the cache. The transport retains the
    scalar path if it cannot allocate the readback buffer.
  - Reuses the active owner handle for `g9_renderer()`/`g9_timing()` probes while
    a session is open; closes the bridge handle under the client lock on
    `g9_end()` / explicit `FreeLibrary`, and lets NT kernel handle cleanup
    invoke `GxpGpuClose()` on unexpected process termination.
  - Handles NT5 `win32k.sys` display-DC clipping in `g9_present()` (checks
    `GetObjectType`/`GetClipBox`/`RectVisible` before GPU readback so hidden,
    minimized, or clipped window DCs do not falsely fail `SwapBuffers` or
    DirectDraw `Blt`/`EndScene`, while keeping strict scanline checks on
    memory DCs and unclipped display DCs). Presentation reuses a top-down
    32-bit DIB section and memory DC for `BitBlt`. The existing
    `SetDIBitsToDevice` path remains available if creation or transfer fails.

- **Local Graphics Core & NT5 Adaptations ([`core/PROVENANCE.md`](core/PROVENANCE.md))**:
  - `drivers/graphics/core/` holds the 47 audited portable C source, header,
    `.def`, `.inc`, and `.rc` files locally inside GlassXP (zero Win9x
    binaries, zero build outputs, and zero external `Glass9x` dependency).
    `verify_build.py` checks that `core/` is local inside GlassXP with no
    symlinks and hashes all local core sources into `e2e_report.json`.
  - The two GL libraries use [the NT WGL adapter](gl_nt5.c). It associates
    pixel formats with a window or memory DC. The smoke client checks
    double-buffered window rendering and then acquires a second context
    on a 32-bit bitmap and inspects the presented pixels.
  - The build applies [the DirectDraw patch](ddraw_nt5.patch) to a build
    copy of `core/ddraw/ddraw.c` under `build/graphics` with zero patch fuzz.
    Both the DLL and the sanitized host exercise use that copy. The optional
    Direct3D 7 library loads from the same directory as the converter.
  - [Source keys and stretching](ddraw_blit.inc) use a texture with a
    transparent mask and two GPU triangles on an eligible primary or
    video-memory surface. Standalone offscreen draws use a temporary GPU
    context and copy back only the affected area. Ordinary RAM blits,
    incompatible formats and clipped sprites can use CPU processing.
    A failed GPU submission returns an error. The physical verifier checks
    the keyed draw and the stretched draw independently.

- **NT5 Probe & Smoke Clients**:
  - [`gxp_probe.c`](gxp_probe.c) -> `GXPGPU.EXE`: standalone NT5 (`5.0`/`5.1`)
    console probe. Default invocation is read-only (`GXP_IOCTL_INFO` +
    `GXP_GPU_OP_PROBE`). Optional `/render` loads sibling `GXPGPU.DLL` from the
    executable's own directory (`LoadLibraryExA(..., LOAD_WITH_ALTERED_SEARCH_PATH)`),
    verifies `"Apple M3 Max"` before and during an active session, and checks
    bounded `64x64` triangle rendering, `g9_read`, and 32-bit GDI `DIBSection`
    presentation directly against the DIB pixel buffer (independent of 4-bit
    VGA desktop color depth).
  - [`gxp_glchk.c`](gxp_glchk.c) -> `GXPGLCHK.EXE`: standard Win32 OpenGL 1.1
    client (`-lopengl32 -lgdi32 -luser32 -lkernel32` only) using a visible
    topmost `320x240` window, verifying GDI32 pixel format forwarding,
    `GL_DOUBLEBUFFER`, 2x2 RGBA `GL_REPLACE` texture, 16-bit `GL_LESS` depth,
    `GL_SRC_ALPHA` blend, and `SwapBuffers` (`/hw` requires
    `GL_VENDOR == "GlassXP"` and `GL_RENDERER == "Apple M3 Max"`).
  - [`gxp_ddchk.c`](gxp_ddchk.c) -> `GXPDDCHK.EXE`: standard Win32 DirectDraw 7
    + Direct3D 7 client (`DDRAW.DLL` + `USER32`/`KERNEL32` only) using a visible
    topmost `320x240` window, verifying `GetDeviceIdentifier`, mandatory
    `IDirect3D7` + `EnumDevices` HAL probe, colorfill, `>256px` tiled `Blt`,
    `Lock` readback, `IDirect3D7` `GetCaps` + 16-bit Z-test + untextured and
    2x2 textured `DrawPrimitive` + hardware `Lock` readback, and post-D3D7 2D
    primary handoff via sibling `G9XD3D.DLL` (`/hw` requires `"Apple M3 Max"`
    on both DirectDraw and D3D7 HAL and `"GXPGPU.DLL"` as the DirectDraw
    driver).

## Build, Static Audit, and Host E2E

All build outputs go to `../../build/graphics/`.

```sh
# 1. Cross-build all NT5 artifacts against local drivers/graphics/core/
make -C drivers/graphics all

# 2. Run static PE32/NT5/i486/no-CRT/no-user-port-IO/no-kernel-FPU + native .sys link audit
make -C drivers/graphics verify

# 3. Run ASan+UBSan host E2E suites and emit ../../build/graphics/e2e_report.json
make -C drivers/graphics e2e
```

## App-Local Staging on Windows 2000 Pro SP4 / XP Pro SP3

**Never replace `%SystemRoot%\system32\opengl32.dll` or `ddraw.dll`.** Windows
File Protection (WFP/SFC) guards system DLLs, and these partial frontends are
strictly opt-in per application.

1. Ensure the GlassXP kernel bridge driver (`\\.\GlassXP`) with `gpu_kernel.o`
   linked is installed and running on a verified J516c AGX host.
2. Run read-only GPU probe first from a command prompt:
   ```bat
   GXPGPU.EXE
   ```
   Confirm `G9_HW_READY=1` and `G9_ADAPTER=0x47396031 (Apple M3 Max)` (exit `0`).
   Optionally place `GXPGPU.DLL` beside `GXPGPU.EXE` and run `GXPGPU.EXE /render`.
3. For an opt-in OpenGL application, stage together in the application's own
   directory:
   - `OPENGL32.DLL`
   - `GXPGPU.DLL`
   (Optional on Windows 2000/XP if an app calls `LoadLibrary("opengl32.dll")`
   or `GDI32` before static import resolution: add an empty `<APP>.EXE.local`
   file in the same directory to enable NT5 DLL Redirection.)
   Test with `GXPGLCHK.EXE /hw`.
4. For an opt-in DirectDraw / Direct3D 7 application, stage together in the
   application's own directory:
   - `DDRAW.DLL`
   - `G9XD3D.DLL`
   - `GXPGPU.DLL`
   (Note: `DDRAW.DLL` dynamically resolves `G9XD3D.DLL` from its own directory
   via `LoadLibraryExA(..., LOAD_WITH_ALTERED_SEARCH_PATH)`, so `G9XD3D.DLL`
   must reside beside `DDRAW.DLL` — loading `DDRAW.DLL` alone without
   `G9XD3D.DLL` alongside it will leave Direct3D 7 unavailable.)
   Test with `GXPDDCHK.EXE /hw`.

## Qualification Status & Known Gaps

- **Host cross-build & static audit (`make verify`)**: **PASS** (macOS host with
  `i686-w64-mingw32-gcc 16.2.0`; verified `gpu_kernel.o` standalone & native
  NT 5.0 `.sys` link with HAL-only imports and zero FPU; verified all 5 DLLs and
  3 EXEs for PE32 subsystem 5.0, i486-only ISA, zero CRT/libgcc, zero user-mode
  port I/O, `.reloc`, and cross-DLL symbol resolution).
- **Host-emulated E2E (`make e2e`, ASan + UBSan)**: **PASS** (verifies real
  `gpu_kernel.c` + real `gxp_gpu_client.c` + local `core/render.h`/
  `core/raster.h`/`core/geometry_engine.h` + patched `core/ddraw/ddraw.c` across
  kernel fail-closed admission, scalar & streaming/grouped/geometry/mipmap
  transport, multi-chunk `1280x800` readback, owner crash cleanup, and windowed
  + fullscreen DirectDraw 7; artifact written to
  `../../build/graphics/e2e_report.json`).
- **Guest qualification** is recorded in [the J516c log](../../docs/j516c.md).
  Require live renderer identity, matching pixel readback and clean shutdown
  on each guest. The host verifiers alone cannot establish those results.
- **Graphics core frontend limitations**:
  - Single active GPU session per host (`G9R1` single-vCPU hardware constraint);
    OpenGL and Direct3D 7 contexts cap at `640x480` (DirectDraw/raw surface up
    to `1280x800`).
  - No registered OpenGL ICD or system-wide DirectDraw HAL. The separate
    [D3D8](../d3d8/README.md) and [D3D9](../d3d9/README.md) converters
    implement fixed-function subsets and use the same GXPGPU transport.
    Place the relevant DLL and GXPGPU.DLL next to the application on a
    disposable disk. Leave the Windows system libraries intact.
  - The renderer name comes from the live adapter. The WGL adapter has
    64 pixel format slots. These application-local libraries implement
    subsets of the APIs. They have no system-wide registration.
  - `gpu_kernel.c` currently whitelists only `G9_T6031` (`0x47396031`) as a
    verified live hardware adapter; any future Mac GPU generation requires
    explicit firmware & protocol verification rather than guessed admission.
  - Host E2E directly executes `ddraw.c` (via `core/ddraw/host_win32_shim.h`
    and `G9DD_HOST_E2E`) and the full `g9xgpu.h` transport surface; `g9xgl.c`
    and `g9xd3d.c` are verified via NT5 cross-build/symbol/ABI audit here and
    require guest runs of `GXPGLCHK.EXE /hw` and `GXPDDCHK.EXE /hw` for runtime
    verification on NT5.
