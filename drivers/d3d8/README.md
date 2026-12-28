# Direct3D 8 on NT 5 x86

Use the application-local `D3D8.DLL` and `GXPGPU.DLL` from the graphics
package together on an isolated guest. The GlassXP bridge must already be
running. Do not register these DLLs or overwrite Windows files.

[The D3D8 entry points](d3d8.c) translate fixed-function state, vertex and
index buffers, texture formats and surface readback into the [shared D3D7
pipeline](d3d7_core.c). The build embeds the local `../graphics/core/d3d/`
pipeline and uses the NT driver transport. There is no separate D3D7 runtime
dependency. Both NT guests use the same binaries. A missing hardware renderer
must fail device creation.

The converter supports one texture stage, textures up to 256×256, D16
depth, and a hardware-backed three-program PS 1.1 subset (`mov r0, v0`;
`tex t0 + mov r0, t0`; `tex t0 + mul r0, t0, v0`) lowered to the AGX
pipeline without advertising `D3DPS_VERSION(1, 1)` in `D3DCAPS8`. It does
not support vertex shaders, general pixel shaders or constants, hardware
transform and lighting, multisampling, stencil, compressed textures or
multiple stages. See [failure modes](FAILURE-MODES.md) before extending
capability reports.

Run `make verify` from the repository root. The host run reuses the real
GXPDRAW scene and writes `build/graphics/d3d8_e2e_report.txt`. On each
private J516c guest, the [lab workflow](../../tools/lab/README.md) requires
the app-local HAL, successful pixel probes and a distinct set of matched
GPU submissions. These checks cover a subset of the API. Test each game
separately.
