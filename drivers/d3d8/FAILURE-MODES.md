# GlassXP App-Local Direct3D 8 Converter — Failure Modes

Pre-implementation failure-mode analysis per `AGENTS.md`.

## 1. Hardware Admission & No Software Fallback

1. **Absent or Non-Hardware AGX Adapter**
   - *Failure*: Returning a software rasterizer or claiming HAL support when
     `\\.\GlassXP` is missing, AGX T6031 failed init, or a CPU comparator
     (`G9_COMPARATOR`) is attached would violate hardware-only admission.
   - *Mitigation*: Gate every HAL capability query (`CheckDeviceType`,
     `CheckDeviceFormat`, `CheckDeviceMultiSampleType`, `CheckDepthStencilMatch`,
     `GetDeviceCaps`, `CreateDevice`) on live `g9_timing() != 0u`, which
     `GXPGPU.DLL` returns exclusively for a verified live `G9_T6031` adapter.
     `D3DDEVTYPE_REF` and `D3DDEVTYPE_SW` always fail with `D3DERR_NOTAVAILABLE`.

2. **Unsupported D3D8 Feature Claims**
   - *Failure*: Advertising `D3DDEVCAPS_HWTRANSFORMANDLIGHT`, programmable
     vertex shaders, full pixel shader version (`D3DPS_VERSION(1, 1)`), 24/32-bit
     Z/stencil formats, multisampling, cube/volume textures, multi-stage
     texturing, or line/point primitives would cause apps to rely on
     unimplemented paths or produce silent wrong pixels.
   - *Mitigation*: Report exact honest `D3DCAPS8` matching the underlying
     `g9xd3d` + `GXPGPU.DLL` AGX pipeline (`VertexShaderVersion = 0`,
     `PixelShaderVersion = 0`, `MaxPixelShaderValue = 0.0f`,
     `MaxSimultaneousTextures = 1`, `MaxTextureWidth = 256`,
     `D3DFMT_D16` depth-only, `D3DMULTISAMPLE_NONE`). Never advertise a full
     shader version for the 3-program PS1.1 hardware subset. Reject unsupported
     requests with explicit `D3DERR_NOTAVAILABLE` / `D3DERR_INVALIDCALL` /
     `D3DERR_UNSUPPORTED*` HRESULTs.

## 2. D3D8 <-> D3D7 Semantic & ABI Drift

1. **Enum Numeric Mismatches**
   - *Failure*: Passing D3D8 enum values verbatim to D3D7 breaks transforms
     (`D3DTS_WORLD == 256` vs `D3DTRANSFORMSTATE_WORLD == 1`), mip filters
     (`D3DTEXF_NONE == 0` vs `D3DTFP_NONE == 1`, `D3DTEXF_POINT == 1` vs
     `D3DTFP_POINT == 2`), and stage-1 cleanup (`SetTexture(1, NULL)`).
   - *Mitigation*: Explicitly translate transform states, texture filter enums,
     D3D8-only render/stage states, and stage `>= 1` NULL texture clears at the
     `d3d7_core.c` bridge boundary.

2. **Default Render State & FVF Differences**
   - *Failure*: D3D8 enables Z-buffering (`D3DRS_ZENABLE = D3DZB_TRUE`) by
     default when `EnableAutoDepthStencil` is `TRUE` (whereas `g9xd3d.c` starts
     with `D3DZB_FALSE`). D3D8 also uses FVF bit `0x20` for `D3DFVF_PSIZE` and
     bit `0x01` to mark programmable vertex shader handles, and permits
     `VertexStreamZeroStride > FVF_size`.
   - *Mitigation*: Synchronize initial `D3DRS_ZENABLE` on `CreateDevice` and
     `Reset`; reject programmable shader handles (`handle & 1`), `D3DFVF_PSIZE`,
     and vertex blending FVFs; repack padded vertex streams cleanly when
     `stride > fvf_size`.

## 3. Texture Pools, Dirty Tracking & Readback

1. **Texture Pool Contract Violations**
   - *Failure*: Allowing `LockRect` on non-dynamic `D3DPOOL_DEFAULT` textures,
     binding `D3DPOOL_SYSTEMMEM` textures for rendering, or failing to re-upload
     a `D3DPOOL_MANAGED` texture modified while already bound to stage 0.
   - *Mitigation*: Reject `LockRect` on `D3DPOOL_DEFAULT`, reject `SetTexture`
     on `D3DPOOL_SYSTEMMEM`/`D3DPOOL_SCRATCH`, implement `UpdateTexture` from
     `SYSTEMMEM` to `DEFAULT`, and track a dirty flag flushed before draw.

2. **Backbuffer Readback & Scene Boundaries**
   - *Failure*: Reading stale CPU mirrors instead of live GPU pixels, locking
     a non-lockable backbuffer, or presenting/locking inside `BeginScene`/`EndScene`.
   - *Mitigation*: Both `CopyRects` (backbuffer -> image surface) and `LockRect`
     (on `D3DPRESENTFLAG_LOCKABLE_BACKBUFFER` only) read directly from live AGX
     hardware via `G9D3DReadPixel` -> `g9_read` (auto-batched by `GXPGPU.DLL`).
     Reject `Present`, `LockRect` on backbuffer, and `CopyRects` while in-scene.

## 4. COM Lifetimes & NT5 ABI Floor

1. **Reference Cycles & Loader-Lock Teardown**
   - *Failure*: `Device -> tex0 -> Device` strong reference cycles leak the
     single AGX GPU session on exit; invoking external COM `Release` inside
     `DllMain(DLL_PROCESS_DETACH)` can deadlock under the OS loader lock.
   - *Mitigation*: Separate external device refs (`ext_ref`) from child-object
     tracking (`child_count`), release bound objects when `ext_ref` hits 0, and
     perform only local GPU teardown on explicit `FreeLibrary` (`reserved == NULL`).

2. **Windows 2000 SP4 / XP SP3 PE32 ABI**
   - *Failure*: Importing CRT/libgcc, post-Win2000 APIs, decorated `@4` exports,
     missing `.reloc`, or emitting i686/SSE/MMX or user-mode port I/O opcodes.
   - *Mitigation*: Build freestanding PE32 subsystem `5.0`, `-march=i486 -mno-sse -mno-mmx`,
     `-nostdlib`, `-Wl,--kill-at`, `--no-insert-timestamp`, importing only
     `GXPGPU.DLL`, `GDI32.dll`, `USER32.dll`, `KERNEL32.dll`, and audit via
     `verify_build.py` and `tools/media/pe_audit.py`.

## 5. PS 1.1 Hardware-Backed Pixel Program Subset

1. **Capability Overclaiming & Unsupported Program Acceptance**
   - *Failure*: Advertising `PixelShaderVersion = D3DPS_VERSION(1, 1)` or
     accepting unsupported PS1.1 instructions/modifiers (`c#` constants, `v1`,
     `add`/`sub`/`mad`/`dp3`/`lrp`/`cnd`/`texkill`/`def`, swizzles, source/dest
     modifiers, partial write masks, stages `t1..t3`, `ps_1_0`/`ps_1_4`/`ps_2_0`,
     or oversized/malformed streams) would silently compute wrong pixels or
     overflow bytecode buffers.
   - *Mitigation*: Keep `PixelShaderVersion = D3DPS_VERSION(0, 0)` and
     `MaxPixelShaderValue = 0.0f` in `D3DCAPS8`. Decode every bytecode stream
     exclusively through `../graphics/gxp_ps1.h` (`gxp_ps1_decode`) accepting
     only `GXP_PS1_DIFFUSE` (`mov r0, v0`), `GXP_PS1_TEXTURE` (`tex t0; mov r0, t0`),
     and `GXP_PS1_MODULATE` (`tex t0; mul r0, t0, v0`), enforce live hardware
     admission (`g9_timing() != 0`) and bounded bytecode size, and keep
     `SetPixelShaderConstant`/`GetPixelShaderConstant` returning
     `D3DERR_NOTAVAILABLE`.

2. **Shader Handle Lifecycle, Stale Aliasing, Bytecode Query & Leaks**
   - *Failure*: Reusing raw slot indices after `DeletePixelShader` lets stale
     handles alias new shaders; deleting the active shader without resetting
     `current_ps = 0` leaves a dangling handle; returning wrong byte sizes or
     skipping `D3DERR_MOREDATA` breaks `GetPixelShaderFunction`; omitting
     cleanup on `DeletePixelShader`, failed `Reset`, device `Release`, or
     explicit `FreeLibrary` leaks copied bytecode buffers.
   - *Mitigation*: Issue generation-tagged non-zero handles
     (`(gen << 8) | (slot + 1)`), reject `0`, unknown, or deleted handles on
     bind/query/delete, automatically unbind `current_ps = 0` when deleting the
     active shader, preserve the exact input `DWORD` bytecode copy for
     `GetPixelShaderFunction` (supporting `pData == NULL` byte-size query and
     `D3DERR_MOREDATA` on undersized buffers), and free all slot buffers on
     delete, failed reset, device teardown, and `DLL_PROCESS_DETACH`.

3. **Fixed-Function Combiner Bleed, Clobbering, Unbound `tex t0` & StateBlocks**
   - *Failure*: Allowing fixed-function `D3DTSS_COLOROP`/`ALPHAOP`/`ARG*` or
     `D3DRS_TEXTUREFACTOR` to affect a bound pixel shader (or leaving lowered
     state active after `SetPixelShader(0)` / `DeletePixelShader`) corrupts
     rendered pixels; mutating TSS through COM setters during draw would corrupt
     state-block recording; letting `tex t0` with `tex0 == NULL` fall back to
     D3D7's diffuse color violates D3D8 PS1.1 `(0, 0, 0, 1)` unbound-texture
     semantics; ignoring pixel shader state in `StateBlock` operations or
     applying a state block containing a deleted handle leaves inconsistent
     device state.
   - *Mitigation*: Save, lower, and unconditionally restore `G9D3DDevice7`'s
     combiner fields (`tss_colorop/arg1/arg2`, `tss_alphaop/arg1/arg2`,
     `texture_factor`) directly inside `d3d7_core.c` around every draw and
     `ValidateDevice` call while preserving stage-0 sampler states, depth,
     alpha test, alpha blend, fog, and vertex lighting. Lower unbound `tex t0`
     (`tex0 == NULL`) to `(0, 0, 0, 1)` for `GXP_PS1_TEXTURE` and
     `(0, 0, 0, v0.a)` for `GXP_PS1_MODULATE`. Track D3D8 pixel shader binding
     alongside D3D7 state blocks (`D3DSBT_ALL`, `D3DSBT_PIXELSTATE`, and
     recorded `SetPixelShader`), rejecting `ApplyStateBlock` if its recorded
     shader handle was deleted.

4. **E2E False Positives & Stock System Runtime Regressions**
   - *Failure*: Testing PS1.1 with fixed-function state that yields the same
     output as the shader cannot distinguish shader lowering from fixed state;
     running GlassXP-specific PS1.1 checks against stock Windows 2000/XP
     `d3d8.dll` would break stock conformance baselines.
   - *Mitigation*: Gate the `tools/render/d3d8.c` PS1.1 E2E pass exclusively on
     `GXP_ORIGIN_APP_LOCAL` + `HAL` + non-software + `GXPGPU.DLL`. Drive fixed
     function with distinct cyan `TFACTOR` (`0x20E0E0`) and bound texture while
     verifying distinct pixel output for `ps1_diffuse` (`0xD030D0`),
     `ps1_texture` (`0x28E828` with non-white blue `v0`), `ps1_modulate`
     (`0xE85D28` = yellow texel * pink `v0`), rejected shaders/handles, exact
     `GetPixelShaderFunction` round-trip, and cyan `0x20E0E0` restoration after
     unbind and delete-while-bound.
