# GXPDRAW (`tools/render`)

Original NT 5 x86 (Windows 2000 Pro SP4 / Windows XP Pro SP3) end-to-end pixel readback conformance workload for:

- **OpenGL 1.1** (`opengl11` via dynamic `opengl32.dll`)
- **DirectDraw 2D** (`ddraw` via dynamic `ddraw.dll`, DirectDraw 7 with DirectDraw 1 fallback)
- **Direct3D 7 HAL** (`d3d7_hal` via dynamic `ddraw.dll`, TnLHAL/HAL)
- **Direct3D 7 RGB Software** (`d3d7_rgb` via dynamic `ddraw.dll`, `IID_IDirect3DRGBDevice`)
- **Direct3D 8** (`d3d8` via dynamic `d3d8.dll`, optional when installed, SDK 220/120 fallback)
- **Direct3D 9** (`d3d9` via dynamic `d3d9.dll`, optional when installed, SDK 32/31 fallback)

## Design & Failure Modes Addressed

Before implementation, the following NT 5 failure modes were explicitly accounted for:

1. **CRT/loader mismatch on NT 5.0/5.1**: Built `-ffreestanding -nostdlib -march=i386 -mno-sse -mno-mmx` (subsystem 4.0, zero CRT/UCRT/DirectX static imports; only Windows 2000-safe `kernel32.dll`, `user32.dll`, and `gdi32.dll` ANSI imports).
2. **Missing optional DLLs on stock Windows 2000 Pro SP4**: `opengl32.dll`, `ddraw.dll`, `d3d8.dll`, and `d3d9.dll` are loaded dynamically with `SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX)` so missing DirectX 8/9 DLLs never show popups or fail process launch.
3. **App-local converter isolation vs stock inbox DLLs**: Each DLL is checked in the executable's directory (or `--dll-dir`) first using `LoadLibraryExA(..., LOAD_WITH_ALTERED_SEARCH_PATH)` so converter dependencies resolve app-locally, and an app-local DLL load error is reported as `error / app_local_load_failed` rather than silently falling back to `System32`. Every loaded DLL's origin (`app_local`, `system`, `other`, `missing`), byte size, and SHA-256 are recorded without leaking full private folder paths.
4. **Driver/converter faults**: Each backend runs inside an x86-32 `fs:[0]` SEH trampoline (`seh.S`) so access violations or invalid instructions inside a driver or converter are caught, reported with `exception_code` and `exception_addr`, and do not prevent other backends from running.
5. **Software vs missing vs accelerated discrimination**:
   - `pass_accel`: real draw + readback passed all pixel probes on a hardware driver or accelerated app-local converter.
   - `pass_converter_sw`: real draw + readback passed all pixel probes on an `app_local` software renderer (e.g., Mesa `llvmpipe`/`softpipe`/`swrast`, SwiftShader).
   - `pass_software`: real draw + readback passed all pixel probes on system inbox software emulation (Microsoft OpenGL `GDI Generic` / `PFD_GENERIC_FORMAT`, DirectDraw HEL, D3D7 `RGB`, D3D8/9 `REF`).
   - `fail_pixels`: backend initialized and read back pixels, but one or more conformance probes failed.
   - `unavailable`: DLL missing, unsupported desktop color depth (<=8bpp), or no capable device (e.g., no 3D HAL on unaccelerated VBE/VGA).
   - `error`: mid-run API failure, app-local DLL load failure, or caught SEH exception.
6. **API & desktop bit-depth tolerance**:
   - Canonical `128x128` scene with interior probes (`>= 8 px` from edges) tolerating 16-bit (`R5G6B5`/`X1R5G5B5`), 24-bit (`R8G8B8`), and 32-bit (`X8R8G8B8`/`A8R8G8B8`) surfaces via bitmask decode and channel-depth-aware tolerances.
   - OpenGL 1.1 tries double-buffered and single-buffered pixel formats, `wgl*` and `gdi32` pixel format paths, and reads `GL_BACK` prior to `SwapBuffers` (or `GL_FRONT` when single-buffered).
   - Direct3D 7 enumerates Z-buffer and texture formats, tolerates implicit-Z converters, and falls back across managed/system/video texture pools.
   - Direct3D 8/9 tolerate DX8.1/8.0 and DX9.0c/9.0 SDK versions, `R8G8B8`/`X8R8G8B8`/`UNKNOWN` backbuffer negotiation, and `CopyRects`/`GetRenderTargetData` with lockable backbuffer fallback.

## Conformance Workload

### 3D Canonical Scene (`128x128`, 13 probes: `opengl11`, `d3d7_hal`, `d3d7_rgb`, `d3d8`, `d3d9`)
- **Clear & RGB order**: `#142846` background (`bg_corner`, `bg_outside`).
- **Solid rasterization**: top-left right triangle `#DC3020` (`tri_solid` inside, `bg_outside` outside hypotenuse).
- **Gouraud interpolation**: top-right RGB vertex-colored triangle checked at two asymmetric interior points (`grad_top` `#A63F3B`, `grad_bl` `#3A3FA7`).
- **Z-buffer ordering**: base green `#18C838` at `Z=0.50`, far magenta at `Z=0.80` (`depth_reject`), near cyan `#18B8E8` at `Z=0.25` (`depth_pass`).
- **Alpha-test color + depth preservation**: `Z=0.10` alpha-rejected white (`alpha=64`, `GREATER 128`) followed by `Z=0.30` opaque amber `#E8A818` (`alpha_cutout`).
- **Alpha blending**: `SRC_ALPHA / INV_SRC_ALPHA` purple (`alpha=128`) over base green yielding `#807090` (`alpha_blend`).
- **2D texture mapping**: `16x16` 4-quadrant `NEAREST`/`POINT` clamped texture mapped across bottom-right quad (`tex_tl`, `tex_tr`, `tex_bl`, `tex_br`).

### Application-local D3D8 and D3D9 shader scene

Each GlassXP HAL adds three [pixel shader checks](../../drivers/graphics/ps1.md)
after the canonical scene. The diffuse, texture and modulation programs
must override deliberately conflicting fixed-function state. Unbinding
must restore the original state. The exercises also check invalid programs,
object or handle lifetime and retrieval of the original bytecode.

Require `module_origin=app_local`, `checks_passed=16`, `checks_total=16`
and passing `probe.ps1_diffuse`, `probe.ps1_texture` and
`probe.ps1_modulate` results for each converter. The canonical canvas
digest excludes the later shader scene. System runtimes retain the original
13 probes. Full programmable shader capabilities remain disabled.

### DirectDraw 2D Scene (`128x128`, 8 probes: `ddraw`)
- Full-surface `DDBLT_COLORFILL` (`dd_bg`) and subrect `DDBLT_COLORFILL` (`dd_fill_rect`).
- CPU-locked `32x32` sprite upload + opaque surface-to-surface `Blt` (`dd_copy_top`, `dd_copy_mid`, `dd_copy_bot`).
- `DDCKEY_SRCBLT` + `DDBLT_KEYSRC` cutout blit preserving amber background (`dd_ckey_pass`, `dd_ckey_skip`).
- Stretched subrect `Blt` (`dd_stretch_bot`).

## Cross-Build (macOS / Linux Host)

```sh
cd tools/render
make
make verify
```

Produces `../../build/GXPDRAW.EXE` with deterministic PE timestamps (`--no-insert-timestamp`).

## Guest Execution & Verification

Copy `build/GXPDRAW.EXE` into a private folder on a disposable Windows 2000 Pro SP4 or Windows XP Pro SP3 guest (at 16-bit, 24-bit, or 32-bit desktop color depth):

```bat
REM Stock OS baseline (preserve binary CRLF via --out)
GXPDRAW.EXE --out STOCK.TXT

REM Optional: drop app-local converter DLL(s) (opengl32.dll, ddraw.dll, d3d8.dll, d3d9.dll)
REM into the same private folder and re-run
GXPDRAW.EXE --out CONV.TXT

REM Optional: also write 128x128 P6 PPM captures for visual inspection
GXPDRAW.EXE --out CONV.TXT --dump FRAME
```

Verify the deterministic `report_sha256` integrity footer and compare stock vs converter runs on the host:

```sh
python3 tools/render/verify_report.py STOCK.TXT
python3 tools/render/verify_report.py --compare STOCK.TXT CONV.TXT
```

Note: Cross-build verification confirms PE32 i386 headers, NT 5.0-safe imports, absence of SIMD/CMOV instructions, and build reproducibility on the host; on-guest execution on Windows 2000 Pro SP4 and Windows XP Pro SP3 must be recorded separately as guest evidence.
