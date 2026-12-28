# GlassXP NT5 Graphics Transport & App-Local Acceleration — Failure Modes

Pre-implementation failure-mode analysis per `AGENTS.md`. Every failure mode
below is addressed in design and verified mechanically by `make verify` and
`make e2e`.

## 1. Kernel G9R1 Backend (`gpu_kernel.c`)

1. **Wrong IRQL / Reentrancy / Uninitialized Output Length**
   - *Failure*: `GxpGpu()` invoked above `PASSIVE_LEVEL`, or returning an error
     without zeroing `*written`, causing `IoCompleteRequest` to copy stale
     kernel pool bytes back to user mode.
   - *Mitigation*: Require `written != NULL` first, immediately set `*written = 0`,
     and enforce `KeGetCurrentIrql() == PASSIVE_LEVEL` before touching any state
     or hardware port.

2. **Arbitrary Port Access / Guest Pointer Dereference / NonPagedPool Exhaustion**
   - *Failure*: Accepting a user-chosen port number, user pointer, or an
     unbounded upload/readback buffer size (e.g., 4 MiB full `1280x800` frame
     in one `METHOD_BUFFERED` IOCTL) could probe arbitrary I/O ports, crash the
     kernel, or exhaust NT5 `NonPagedPool`.
   - *Mitigation*: Hardcode ONLY the five 32-bit G9R1 ports (`G9_BASE`,
     `G9_DATA`, `G9_STATUS`, `G9_ADAPTER`, `G9_TIMING`) via HAL port routines.
     Pass zero pointers across the IOCTL boundary. Cap every chunked upload and
     readback IOCTL at `GXP_GPU_MAX_CHUNK_WORDS = 16384` dwords (`64 KiB`
     payload), checking `count <= GXP_GPU_MAX_CHUNK_WORDS` before multiplying by
     `sizeof(ULONG)` so integer overflow cannot bypass buffer-length checks.
     Require exact `input` lengths and non-zero/zero reserved header fields.

3. **METHOD_BUFFERED Input/Output Aliasing Corruption**
   - *Failure*: In `METHOD_BUFFERED`, `buffer` holds BOTH the request input and
     the response output. Writing response words before finishing reads of all
     request fields corrupts request parameters.
   - *Mitigation*: Copy all input header/request fields into stack locals before
     writing any byte to `buffer` (especially in `GXP_GPU_OP_PROBE`,
     `GXP_GPU_OP_OPEN`, and `GXP_GPU_OP_READ_PIXELS`).

4. **Silent CPU Fallback or Accepting Inactive/Unrecognized Hardware Adapter**
   - *Failure*: Opening a GPU session when `G9_BASE != G9_MAGIC` (absent device,
     floating `0xFFFFFFFF`), when `G9_ADAPTER == 0` (J516c AGX startup failed
     or faulted), or when `G9_ADAPTER == G9_COMPARATOR` (`0x47390001`, ARM64 CPU
     or host reference comparator) would silently fall back to non-hardware
     rendering or write to unrecognized ports.
   - *Mitigation*: `GXP_GPU_OP_PROBE` is strictly read-only (zero port writes)
     and reports live `magic`, `adapter`, `timing`, and `hardware_ready`
     (`magic == G9_MAGIC && adapter == G9_T6031`). `GXP_GPU_OP_OPEN` and every
     active mutating/rendering op check `READ_PORT_ULONG(G9_BASE) == G9_MAGIC`
     AND `READ_PORT_ULONG(G9_ADAPTER) == G9_T6031` BEFORE any port write,
     failing closed (`STATUS_NO_SUCH_DEVICE` / `STATUS_DEVICE_NOT_READY`) with
     zero port writes on mismatch and latching `failed = 1` on mid-session
     hardware dropout or firmware draw error until explicit close.

5. **Partial Upload Desynchronization & Stuck Firmware Surface on Crash**
   - *Failure*: A client starts `GXP_GPU_OP_UPLOAD_BEGIN`, sends fewer chunks
     than expected, and either issues a draw/read or crashes. Without cleanup,
     the firmware stays stuck in upload mode or retains an open surface / active
     VGA scanout lease (`G9_SHOW`).
   - *Mitigation*: Kernel tracks `upload_active`, `upload_kind`, `upload_w`,
     `upload_h`, `upload_levels`, `upload_expected`, and `upload_sent`. Any
     non-upload command (except `CLOSE`/`UPLOAD_ABORT`) fails closed while an
     upload is incomplete. `GXP_GPU_OP_UPLOAD_ABORT` resets only the partial
     upload via invalid doorbell `0` (preserving the live surface and prior
     texture per `render.h`). `GxpGpuClose()` sends `G9_CLOSE` (guarded by live
     `G9_BASE == G9_MAGIC`) and resets all kernel state on owner handle cleanup,
     never leaking kernel pool memory (zero `ExAllocatePool` calls).

6. **x87/MMX/SSE Floating-Point Corruption in Kernel Mode**
   - *Failure*: Touching x87/MMX/SSE registers inside `gpu_kernel.c` without
     `KeSaveFloatingPointState` corrupts user-mode floating-point state on x86
     Windows 2000/XP.
   - *Mitigation*: `gpu_kernel.c` uses 100% pure 32-bit integer arithmetic
     (`ULONG`). `make verify` disassembles `gpu_kernel.o` and rejects any x87,
     MMX, or SSE instruction.

7. **Missing HAL Exports or Freestanding Compiler-Synthesized Calls**
   - *Failure*: MinGW `<ddk/ntddk.h>` defines `RtlZeroMemory`/`RtlCopyMemory`
     or GCC synthesizes `memset`/`memcpy`/`___chkstk_ms`, causing unresolved
     symbols when linking into a kernel `.sys` driver.
   - *Mitigation*: Compile with `-ffreestanding -fno-builtin
     -fno-tree-loop-distribute-patterns -fno-stack-protector`, use explicit
     bounded loops with small stack frames, and link-check `gpu_kernel.o`
     against `-lntoskrnl -lhal` in `make verify` verifying ONLY `HAL.dll`
     imports (`KeGetCurrentIrql`, `READ_PORT_ULONG`, `WRITE_PORT_ULONG`,
     `READ_PORT_BUFFER_ULONG`, `WRITE_PORT_BUFFER_ULONG`).

## 2. User-Mode NT5 Transport (`GXPGPU.DLL`)

1. **Privileged Port Instructions in Ring-3**
   - *Failure*: Executing any `in`/`out`/`ins`/`outs` instruction in user mode
     traps with `STATUS_PRIVILEGED_INSTRUCTION` (`0xC0000096`) on Windows
     2000/XP.
   - *Mitigation*: All hardware communication flows strictly through
     `CreateFileA(GXP_PATH, GENERIC_READ|GENERIC_WRITE,
     FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)` and
     `DeviceIoControl(..., GXP_IOCTL_GPU, ...)`. `make verify` disassembles
     every user-mode DLL and EXE and fails on any port I/O opcode.

2. **Single GPU Owner File Contention During Active Session**
   - *Failure*: Calling `g9_renderer()` or `g9_timing()` while a surface is
     open (`g9_begin()` holds the single GPU owner handle) would fail if it
     opened a second `\\.\GlassXP` handle that the bridge driver rejects as
     non-owner.
   - *Mitigation*: Protect the active handle with a `CRITICAL_SECTION` and reuse
     the open owner handle for `GXP_GPU_OP_PROBE` queries while a session is
     live; open and immediately close a transient probe handle only when no
     session is active.

3. **Unaligned Stride, Oversized Blits, or Stale Client Caches**
   - *Failure*: Passing `pitch > w` raw to `GXP_GPU_OP_UPLOAD_CHUNK` corrupts
     rows; exceeding `GXP_GPU_MAX_CHUNK_WORDS` in one IOCTL fails kernel
     validation; failing to invalidate `color_uniform`/`depth_uniform`/
     `present_state`/`tex_cache` on any failed IOCTL serves stale pixels.
   - *Mitigation*: Repack strided rows tightly into a reusable `GlobalAlloc`
     scratch buffer (`io_buf`, avoiding stack allocation / `___chkstk_ms`),
     select inline vs multi-chunk IOCTLs automatically at the 16,384-dword
     threshold, abort partial kernel uploads on mid-transfer failure, and
     invalidate all caches before/on failure.

4. **Windows 2000/XP Desktop Bit Depth vs 4-bit VGA Dithering**
   - *Failure*: Applying 4-bit Bayer dithering to 8/16/24/32-bit NT5 desktops
     corrupts presented colors, whereas skipping it on 4-bit VGA fallback hides
     dark colors.
   - *Mitigation*: Gate 4-bit spatial dithering strictly on `GetObjectType(hdc)
     == OBJ_DC && DT_RASDISPLAY && BITSPIXEL * PLANES == 4`, leaving 32-bit
     `BI_RGB` raw precision untouched on normal NT5 desktops and memory DCs.

5. **Loader-Lock Unsafe Teardown in `DllMain`**
   - *Failure*: Calling `DeviceIoControl`/`GlobalFree` or blocking on locks
     during process termination (`DLL_PROCESS_DETACH` with `reserved != NULL`)
     can deadlock under the NT5 loader lock.
   - *Mitigation*: Perform full `g9_end()` teardown on explicit `FreeLibrary`
     (`reserved == NULL`). On process termination (`reserved != NULL`), let the
     NT kernel close the open `\\.\GlassXP` handle automatically, which invokes
     `GxpGpuClose()` cleanly outside loader lock.

## 3. Local Graphics Core Adaptation (`G9XGL.DLL`, `OPENGL32.DLL`, `G9XD3D.DLL`, `DDRAW.DLL`)

1. **External Checkout Dependency or Symlink Escapes in `drivers/graphics/core/`**
   - *Failure*: Depending on an external sibling repository or following
     symlinks outside GlassXP makes builds non-standalone and vulnerable to
     external tree drift or unintended path traversal.
   - *Mitigation*: Maintain the minimal audited 47-file portable graphics core
     locally under `drivers/graphics/core/` (with import provenance in
     `drivers/graphics/core/PROVENANCE.md` and zero Win9x binaries/outputs).
     All Makefiles reference local paths only, and `verify_build.py` rejects
     symlinks or out-of-tree core directories while recording SHA-256 digests
     of all local sources in `e2e_report.json`.

2. **Win9x vs NT5 Transport DLL Mixup (`G9XGPU.DLL` vs `GXPGPU.DLL`)**
   - *Failure*: An NT5 build accidentally picking up a Win9x `G9XGPU.DLL` from
     `PATH` would crash on Ring-3 `inl`/`outl`.
   - *Mitigation*: Name the NT5 transport `GXPGPU.DLL` (with exact 1:1 export
     parity checked against `drivers/graphics/core/g9xgpu.def`) and link all
     adapted NT5 DLLs against `libgxpgpu.a`, verifying their PE Import Tables
     reference `GXPGPU.DLL` and never `G9XGPU.DLL`.

3. **Circular `GDI32.DLL <-> OPENGL32.DLL` Recursion & System DLL Replacement**
   - *Failure*: Replacing `%SystemRoot%\system32\opengl32.dll` or `ddraw.dll`
     triggers Windows File Protection (WFP) and breaks unrelated apps. In an
     app-local `OPENGL32.DLL`, calling `GDI32!GetPixelFormat` /
     `DescribePixelFormat` recurses infinitely into `OPENGL32!wgl*`.
   - *Mitigation*: Stage DLLs strictly app-locally beside the target EXE (with
     optional `<APP>.EXE.local` redirection on Windows 2000/XP). Compile
     sibling `compat/compat_wgl.c` alongside `gl/g9xgl.c` and verify zero
     circular `GDI32` pixel-format/swap imports in `OPENGL32.DLL`.

4. **PE32 / NT5 ABI, CRT, or ISA Violations**
   - *Failure*: CRT imports (`msvcrt.dll`/`libgcc`), missing `.reloc` on DLLs,
     decorated `@N` exports, post-Win2000 API imports, or non-i486/SSE opcodes
     could prevent loading on Windows 2000 Pro SP4 / XP Pro SP3 under AuroraCsm.
   - *Mitigation*: Build freestanding (`-nostdlib -march=i486 -mtune=i486
     -mno-sse -mno-mmx`, subsystem `5.0`, `--no-insert-timestamp`), preserve
     `.reloc` on all DLLs, and enforce full PE header / import / export /
     disassembly verification in `make verify`.

## 4. NT5 Probe & Verification Clients (`GXPGPU.EXE`, `GXPGLCHK.EXE`, `GXPDDCHK.EXE`)

1. **Ring-3 COM1 Port Writes Inherited from Win9x Clients**
   - *Failure*: Reusing Win9x lab clients (`GLTEST.EXE`, `DDTEST.EXE`,
     `DXDEMO.EXE`) would embed `outb 0x3f8` instructions in user-mode binaries.
   - *Mitigation*: Write NT5-native console smoke clients using `WriteFile` on
     `STD_OUTPUT_HANDLE` with zero port I/O instructions anywhere in their
     object code or disassembly, verified by `make verify`.

2. **Host-Emulated E2E vs On-Device Qualification Confusion**
   - *Failure*: Mistaking a host-emulated E2E run against local `core/render.h`
     for physical J516c Windows 2000/XP execution.
   - *Mitigation*: Emit `e2e_report.json` with explicit `qualification` fields
     distinguishing `host_cross_build` and `host_emulated_e2e` from
     `on_device_nt5` (`untested` until run on real J516c Win2000 SP4 / XP SP3).
