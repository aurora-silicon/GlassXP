# GlassXP Application-Local Direct3D 9 Converter (`D3D9.DLL`)

Small, honest, application-local Direct3D 9 fixed-function + narrow hardware-backed
PS 1.1 subset converter for Windows 2000 Pro SP4 (`NT 5.0`) and Windows XP Pro SP3
(`NT 5.1`) x86 backed directly by GlassXP's `GXPGPU.DLL` (G9R1 AGX ABI) and reusing
the local `../graphics/core/` fixed-function math, FVF, frustum/2D clipping, sampling,
and lighting headers (`d3d/g9xd3d_pipe.h`, `sampling.h`, `sample_math.h`,
`lighting_math.h`) plus the shared PS 1.1 subset decoder (`../graphics/gxp_ps1.h`).

## Pre-Implementation Failure Modes

1. **Absent or non-T6031 hardware**: Must fail closed (`D3DERR_NOTAVAILABLE`) on
   `GetDeviceCaps`, `CheckDevice*`, and `CreateDevice`, and report live
   `g9_renderer()` (`"GlassXP G9R1 (unavailable)"`) rather than faking hardware
   or falling back to software rasterization.
2. **Coordinate convention mismatch**: Direct3D 9 pre-transformed `XYZRHW`
   vertices place pixel centers at integers `(x, y)`, whereas G9R1 evaluates
   pixel centers at `(x + 0.5, y + 0.5)`. Applying `+0.5f` to `XYZRHW` screen
   coordinates aligns pixel coverage and interpolation identically to D3D9.
3. **Depth / stencil honesty**: G9R1 provides a 16-bit depth buffer without
   stencil. `CheckDeviceFormat` / `CheckDepthStencilMatch` / `CreateDevice`
   must accept only `D3DFMT_D16` and reject `D24S8`/`D32`/`D3DCLEAR_STENCIL`.
4. **Silent success or over-advertised capabilities on unsupported features**:
   MSAA, `D3DDEVTYPE_REF`/`SW`, HW T&L (`D3DCREATE_HARDWARE_VERTEXPROCESSING`),
   wireframe/point primitives, multi-texturing (stage >= 1 non-disable),
   trilinear mipmaps, stencil, vertex shaders, pixel shader constants
   (`Set/GetPixelShaderConstant*`), and unsupported blend/TSS ops must fail with
   explicit D3D9 error HRESULTs. `D3DCAPS9::PixelShaderVersion` must stay
   `D3DPS_VERSION(0, 0)` (with `PixelShader1xMaxValue == 0.0f` and zero `PS20Caps`)
   so applications are never misled into assuming full Shader Model 1.1 support.
5. **Unsupported or malformed PS 1.1 bytecode**: `CreatePixelShader` must reject
   `NULL` bytecode, `NULL` output pointer, unsupported shader versions (`ps_1_0`,
   `ps_1_4`, `ps_2_0`, `vs_*`), unsupported instructions (`add`, `mad`,
   `dp3`, `def`, `texkill`, etc.), constants (`c0`), extra samplers (`t1`),
   specular (`v1`), extra temps (`r1`), swizzles, source/dest modifiers, partial
   write masks, trailing tokens, missing `D3DPS_END()`, or overflowing/zero
   decoded `word_count` with `D3DERR_INVALIDCALL` and `*ppShader = NULL`.
6. **COM pixel shader ABI, bytecode immutability, and lifetime bugs**:
   - `IDirect3DPixelShader9` must expose exact 5-slot vtable layout matching
     `<d3d9.h>` (`QueryInterface`, `AddRef`, `Release`, `GetDevice`, `GetFunction`),
     and `QueryInterface` must accept only `IID_IUnknown` and
     `IID_IDirect3DPixelShader9` (not `IID_IDirect3DResource9`).
   - `CreatePixelShader` must copy decoded bytecode into shader-owned storage so
     mutating/freeing caller memory cannot corrupt `GetFunction`. `GetFunction`
     must support size query (`pData == NULL`), reject undersized buffers
     (`D3DERR_MOREDATA` while writing required byte count), and return exact
     copied bytes on success.
   - `SetPixelShader` must `AddRef` the newly bound shader before releasing the
     prior shader, keep a shader alive if the caller calls `Release()` while it
     is still bound, and release the device reference on `SetPixelShader(NULL)`,
     replacement, `Reset()`, `dev->Release()`, and `DLL_PROCESS_DETACH` without
     forming a `dev <-> ps` reference cycle.
   - `Reset()` must unbind the active pixel shader while keeping shader objects
     from the same device instance valid for re-binding. Destroying and recreating
     a device must bump the device generation so stale shaders from a previous
     device instance cannot alias onto the new device (`SetPixelShader`/`GetDevice`
     must reject them).
7. **PS 1.1 draw lowering and fixed-function state leakage**:
   - A bound PS 1.1 shader must bypass fixed-function TSS (`COLOROP`/`ALPHAOP`/
     `COLORARG*`/`ALPHAARG*`/`TEXTUREFACTOR`) completely, including when
     `D3DTSS_COLOROP == D3DTOP_DISABLE` or `D3DTA_TFACTOR` or an unsupported
     fixed-function alpha/color combination was previously configured.
   - `GXP_PS1_DIFFUSE` (`mov r0, v0`) must emit `v0.rgba` without sampling `tex0`
     even when a texture is bound on stage 0.
   - `GXP_PS1_TEXTURE` (`tex t0; mov r0, t0`) must lower to `G9_TEX | G9_REPLACE`
     so `t0.rgba` (both RGB and Alpha) replaces `v0.rgba` completely.
   - `GXP_PS1_MODULATE` (`tex t0; mul r0, t0, v0`) must lower to `G9_TEX` without
     `G9_REPLACE` so G9R1 computes component-wise `t0.rgba * v0.rgba`.
   - Sampling `tex0 == NULL` under `GXP_PS1_TEXTURE` or `GXP_PS1_MODULATE` must
     not dereference NULL or fall back to fixed-function diffuse; it must lower
     to D3D9 unbound-sampler `(0, 0, 0, 1)` semantics (`0xFF000000` for `TEXTURE`,
     `(v0.a << 24)` for `MODULATE`).
   - Post-pixel-shader stages (Z test/write, depth bias, alpha test, alpha blend,
     fog, scissor, cull, shade mode, `ValidateDevice`) must remain active and
     consistent, and `SetPixelShader(NULL)` must restore fixed-function TSS.
8. **NT 5.0 ABI & cleanliness**: Must build PE32 subsystem `5.0`, pure `i486` +
   `x87`, preferred image base `0x69700000`, `.reloc` present, zero CRT/libgcc,
   zero user-mode port I/O, zero post-Win2000 imports (Win2000 SP4 & XP SP3 floor),
   and exact COM vtable slot counts matching `<d3d9.h>`.

## Build and Verification

```sh
# Cross-build ../../build/graphics/D3D9.DLL (requires ../../build/graphics/libgxpgpu.a)
make -C drivers/d3d9 all

# Static PE32/NT5/i486/ABI audit + unmodified tools/render/d3d9.c compile check
make -C drivers/d3d9 verify

# Full-stack ASan + UBSan host E2E in a private temp directory
make -C drivers/d3d9 e2e
```

## Runtime Dependencies & App-Local Staging

Stage beside the opt-in application (e.g. `GXPDRAW.EXE`):
- `D3D9.DLL`
- `GXPGPU.DLL` (with the GlassXP kernel bridge `\\.\GlassXP` running on live J516c AGX hardware)

System DLL imports (Windows 2000 SP4 & Windows XP SP3 floor):
- `KERNEL32.dll`, `USER32.dll`, `GDI32.dll` (plus `GXPGPU.DLL`).

**Never replace `%SystemRoot%\system32\d3d9.dll`.**

## Supported Subset

- `Direct3DCreate9` (SDK versions 31 and 32) and no-op `D3DPERF_*` hooks.
- Single active `D3DDEVTYPE_HAL` device with `D3DCREATE_SOFTWARE_VERTEXPROCESSING`
  up to `1280x800` (`D3DFMT_X8R8G8B8` / `D3DFMT_A8R8G8B8`) and optional `D3DFMT_D16`.
- `DrawPrimitiveUP`, `DrawIndexedPrimitiveUP`, `DrawPrimitive`, `DrawIndexedPrimitive`
  (`D3DPT_TRIANGLELIST`, `TRIANGLESTRIP`, `TRIANGLEFAN`; 16-bit and 32-bit indices).
- Pre-transformed `XYZRHW` and untransformed `XYZ` FVFs (with optional normal,
  diffuse, specular, and up to 8 2D UV sets), W/V/P/Tex0 transforms, 6-plane
  frustum + 6 user clip planes, viewport & scissor clipping, directional/point/spot
  vertex lighting (up to 8 active lights), linear/exp/exp2/range vertex fog.
- Single-stage texture combiner (`DISABLE`, `SELECTARG1`, `SELECTARG2`, `MODULATE`
  with `TEXTURE`/`DIFFUSE`/`CURRENT`/`TFACTOR`), point/linear min/mag and point
  mipmap filtering, `WRAP`/`CLAMP` addressing, up to `256x256` textures in
  `A8R8G8B8`, `X8R8G8B8`, `A8B8G8R8`, `X8B8G8R8`, `R5G6B5`, `A1R5G5B5`,
  `X1R5G5B5`, `A4R4G4B4` across `MANAGED`/`DEFAULT`/`SYSTEMMEM`/`SCRATCH` pools.
- Hardware-backed PS 1.1 pixel shader subset decoded by `../graphics/gxp_ps1.h`
  (`ps_1_1` `mov r0, v0`; `tex t0` + `mov r0, t0`; `tex t0` + `mul r0, t0, v0`)
  with full `IDirect3DPixelShader9` COM create/bind/get/bytecode/lifetime and
  direct G9R1 pipeline lowering (`G9_TEX`, `G9_REPLACE`, unbound-sampler black).
  All unsupported shaders and pixel shader constants are rejected, and
  `D3DCAPS9::PixelShaderVersion` remains `0.0` (does not claim full PS 1.1).
- `GetRenderTargetData`, lockable backbuffer `LockRect`/`UnlockRect`, `UpdateTexture`,
  `UpdateSurface`, `ColorFill`, `Clear`, `Present` (windowed & fullscreen), `Reset`.

## Limitations

- Single active GPU context per process/host (`G9R1` hardware constraint).
- Fixed-function pipeline plus only the narrow hardware-lowered PS 1.1 subset
  above (`VS 0.0`, caps `PixelShaderVersion = 0.0`): no vertex shaders, no pixel
  shader constants, no general PS 1.1+ arithmetic/multi-stage programs, no
  vertex declarations, no state blocks, no queries, no hardware T&L.
- Single render target (backbuffer only), 16-bit depth without stencil, no MSAA.
- Single texture stage / sampler (`MaxSimultaneousTextures = 1`), max texture
  `256x256`, no cube/volume/compressed (DXT) textures, no trilinear mip filtering.
- Triangles only (no point/line primitives, no wireframe/point fill modes).
- Host E2E validates the full user+kernel+G9R1 stack under ASan+UBSan; on-device
  Windows 2000 SP4 and Windows XP SP3 J516c qualification remains the root
  integrator's responsibility.
