# J516c G15C AGX Firmware Build, Shader, and Attach Workflow

GlassXP builds and attaches the optional J516c (`T6031` / `0x6031`, board `0x46`,
`Mac15,9`, G15C) AGX firmware archive entirely from local sources in
`firmware/agx/`, shared G9R1 headers in `drivers/graphics/core/`, and external
public `AuroraSilicon` (`Glass`) and Aurora Mesa checkouts referenced strictly
read-only by path at build time. No `Glass9x` checkout is required.

No binaries, shader blobs, vendor drops, or private artifacts are stored in
Git. Keep all build outputs in a `0700` (`umask 077`) `$PRIVATE` directory
outside every repository and input tree.

## 1. Layout and Shared Core

| Path | Role |
| --- | --- |
| `firmware/agx/build.py` | Reference-only ARM64 COFF (`aarch64-windows-msvc` / EDK II `CLANGPDB`) builder for `G9AgxG15c.lib` and `G9AgxG15cStandalone.lib`, symbol/alignment/stack auditor, and `lld-link` PE32+ UEFI closed-link probe. |
| `firmware/agx/include/` | Freestanding `<string.h>` shim (`include/freestanding/string.h`) and public J516c contract (`include/g9_agx_platform.h`). |
| `firmware/agx/src/` | Minimal 5-symbol G15C bridge (`g9_agx_g15c_compat.c`), fail-closed J516c resource/carveout validator (`g9_agx_j516c_contract.c`), standalone libc compat (`g9_agx_libc_compat.c`), and UEFI closed-link probe (`g9_agx_efi_link_probe.c`). |
| `firmware/agx/render/` | Native G15C TA/FS shader compiler (`compile_g15c_render.py`, `g9_render_compiler.c`, `shaders/*.{vert,frag}`) and freestanding VDM/PPP/PBE/ZLS/sampler encoder and submitter (`g9_render_*`, `g9_depth*`, `g9_sampler*`). |
| `firmware/agx/dispatch/` | G15C compute shader compiler (`compile_g15c.py`, `pack_g15c.c`, `triangle.cl`) and freestanding compute launch encoder (`g9_dispatch.{h,c}`). |
| `firmware/agx/submit/` | Freestanding 42/42 user UAT mapper and compute job submitter (`g9_submit.{h,c}`). |
| `firmware/agx/firmware/` | Polled BSP platform (`platform.c`, `readback.h`, `game_render.inc`, `render_probe.inc`), UEFI/CSM hooks (`host.inc`, `draw.h`), `gpu.lib` builder (`build.py`), and overlay attacher (`attach.py`). |
| `firmware/agx_readback.py` | NT5 wide-readback variant builder: verifies the reviewed `firmware/agx/firmware/platform.c` digest, injects `firmware/agx_readback.inc`, and invokes the local `--game-render --sampler` builder. |
| `drivers/graphics/core/` | Shared local G9R1 core (`protocol.h`, `raster.h`, etc.) used by `firmware/agx/firmware/{build.py,attach.py}`, `firmware/agx_readback.py`, and `Tools/LegacyCsm/graphics/overlay.py`. |
| `firmware/backend.py` | Compile-time J516c target/ADT gate (`backend_args(parser, "graphics")`) imported by `firmware/agx/firmware/attach.py`. |

## 2. Provenance

All sources under `firmware/agx/` are public MIT-licensed project-authored
files integrated from sibling `Glass9x/drivers/graphics/agx/` (plus the compute
shader compiler trio `compile_g15c.py`, `pack_g15c.c`, and `host/triangle.cl`
from `Glass9x/drivers/graphics/`) at base commit
`2f8d1ff8a6c61d1bbc1f14abe7fe4aa3a1093748` with the qualified native TA/FS
renderer, nearest hardware sampler, Z32F depth probe, and 60-command group
updates.

Local path-only adaptations relative to `Glass9x`:

- `firmware/agx/firmware/platform.c`, `firmware/agx/firmware/readback.h`, and
  `firmware/agx/dispatch/g9_dispatch.c` include `"protocol.h"` via
  `-I drivers/graphics/core` instead of `../../protocol.h`.
- `firmware/agx/dispatch/pack_g15c.c` includes `"g9_dispatch.h"` from its own
  directory; `firmware/agx/dispatch/compile_g15c.py` compiles local
  `firmware/agx/dispatch/triangle.cl` (byte-identical to `Glass9x`
  `host/triangle.cl`, SHA-256
  `25bc2d0d8a17d3ab332a6890bffc32fde34d7bbfd0f799aedb546f8aa1a66dad`).
- `firmware/agx/firmware/attach.py` adds `firmware/` (`parents[2]`) to
  `sys.path`, imports `backend_args` from `backend`, requires `--target j516c`
  (`args.device["target"] == "j516c"` and `args.device["backend"] == "g15c"`),
  and reads `protocol.h` and `raster.h` from `drivers/graphics/core/`.
- `firmware/agx_readback.py` drops the former positional `glass9x` argument,
  stages `firmware/agx/` and `drivers/graphics/core/protocol.h` locally, and
  pins the reviewed `firmware/agx/firmware/platform.c` SHA-256
  (`ff8e04f534326928dc17142022b9df588a3ac84a6d09f8bcc021d9918fd25f47`, differing
  from `Glass9x` `f4977c97...` solely in `#include "protocol.h"`).

All GLSL/OpenCL shader sources (`render/shaders/*` and `dispatch/triangle.cl`)
and the pinned G15C shader bundle fingerprints are unchanged. Upstream
`AuroraSilicon/drivers/AppleAgxWddm/core` and Aurora Mesa files remain
referenced strictly read-only at build time and are never vendored into
GlassXP.

## 3. Preserved J516c Guards

- **Compile-time target lock**: `firmware/agx/firmware/attach.py` validates
  `--target j516c` through `firmware/backend.py` (`T6031`, board `0x46`,
  `Mac15,9`, live ADT nodes, `backend == "g15c"`).
- **Live hardware admission (`host.inc`, `platform.c`, `g9_agx_j516c_contract.c`)**:
  Requires a single bootstrap vCPU and a RAM disk at admission. The [NT multiprocessor profile](smp.md) starts the other processors separately. Verifies live `/chosen/chip-id == 0x6031`,
  `/chosen/board-id == 0x46`, SGX/ASC MMIO windows (`0x408000000` /
  `0x40a400000`), known T6031 RTKit firmware UUIDs (`3514.41` / `3514.60`),
  all 7 iBoot carveouts, and UEFI memory-map disjointness from OS RAM.
- **Stage-1 GCD guard split and teardown (`attach.py`)**: Splits the fallback
  memory guard around `0x408000000..0x40a46c000` when `G9GpuAdmitted` is live
  and installs `g9_hw_stop()` on every `CloseLegacyPower` and fatal park path.
- **Non-recycling DMA pool and fail-closed execution**: Reserves `1600 MiB` WC
  plus a `32 MiB` cached CPU tail below 4 TiB for the session lifetime, never
  maps guest pointers into the GPU, and never silently falls back to CPU draws.
- **Receipt and layout pins**: `build.py` checks `manifest.json` upstream file
  digests, `G9AgxG15c.lib` digest, shader source digests, and pinned G15C
  compiled payload hashes; `attach.py` verifies `gpu.json` mode/library hashes,
  `game_group_limit == 60`, and exact `drivers/graphics/core/protocol.h` parity
  for `--game-render`; all scripts refuse symlinks in overlays and refuse
  outputs inside GlassXP or input trees under `umask 077`.

## 4. Exact Standalone Commands

Run from the `GlassXP` repository root with `umask 077` and `$PRIVATE` set to a
fresh private directory outside all Git repositories.

Qualified public upstream revisions:

- `GLASS`: `AuroraSilicon` checkout at
  `78315cf42627554afe978f2772367aa3c7eb40d3`
- `MESA_NATIVE_TOOLS`: prebuilt Aurora Mesa native-tools root (`bin/`,
  `build/`, `src/`) from Mesa `ebfe71e4617165995738b09719e2172923b02c74`
- Host tools: Homebrew LLVM (`clang`, `llvm-lib`, `llvm-ar`, `llvm-nm`,
  `llvm-objdump`, `llvm-readobj`, `lld-link`), `glslangValidator`, `spirv-val`,
  `ninja`, and Python 3 with Mako (for `AGX3b.xml` disassembly generation).

```sh
set -eu
umask 077
export PATH="$(brew --prefix llvm)/bin:$PATH"
export CLANG=clang LLVM_LIB=llvm-lib LLVM_AR=llvm-ar
```

### 4.1 Prepare the G15C Engine (`$ENGINE`)

Compiles `G9AgxG15c.lib`, `G9AgxG15cStandalone.lib`, `manifest.json`, symbol
and codegen audits, the ARM64 PE32+ UEFI closed-link probe, and
`evidence.sha256` directly from `$GLASS/drivers/AppleAgxWddm/core`:

```sh
python3 -B firmware/agx/build.py "$GLASS" "$PRIVATE/engine"
(cd "$PRIVATE/engine" && shasum -a 256 -c evidence.sha256)
ENGINE="$PRIVATE/engine"
```

### 4.2 Prepare G15C Shaders (`$SHADER`)

Choose the shader bundle matching the firmware profile you plan to build.

**Native TA/FS game renderer with hardware nearest `texelFetch` (used by
`firmware/agx_readback.py` and `--game-render --sampler`)**:

```sh
python3 -B firmware/agx/render/compile_g15c_render.py \
  "$MESA_NATIVE_TOOLS" "$PRIVATE/shaders-game-sampler" --game --sampler
SHADER="$PRIVATE/shaders-game-sampler"
```

**Native TA/FS game renderer without hardware sampler (`--game-render`)**:

```sh
python3 -B firmware/agx/render/compile_g15c_render.py \
  "$MESA_NATIVE_TOOLS" "$PRIVATE/shaders-game" --game
```

**Native TA/FS boot probe or Z32F depth probe (`--render-probe` /
`--depth-probe`)**:

```sh
python3 -B firmware/agx/render/compile_g15c_render.py \
  "$MESA_NATIVE_TOOLS" "$PRIVATE/shaders-probe"
```

**Compute G9R1 triangle kernel (default non-`--game-render` compute profile)**:

```sh
python3 -B firmware/agx/dispatch/compile_g15c.py \
  "$MESA_NATIVE_TOOLS" "$PRIVATE/shaders-compute"
```

### 4.3 Build `gpu.lib` and `gpu.json`

**NT5 wide-readback variant (standard GlassXP timed desktop profile,
`--game-render --sampler`)**:

```sh
python3 -B firmware/agx_readback.py \
  "$GLASS" "$ENGINE" "$SHADER" "$PRIVATE/nt5-readback"
GPU_LIB="$PRIVATE/nt5-readback/gpu.lib"
```

**Standard `firmware/agx/firmware/build.py` profiles**:

```sh
# Native TA/FS game renderer (+ optional --sampler):
python3 -B firmware/agx/firmware/build.py \
  "$GLASS" "$ENGINE" "$SHADER" "$PRIVATE/gpu-game" --game-render --sampler

# Boot probe (init + power-off only; shader arg is unused by --probe):
python3 -B firmware/agx/firmware/build.py \
  "$GLASS" "$ENGINE" "$SHADER" "$PRIVATE/gpu-probe" --probe

# Fixed TA/FS color render probe or Z32F depth probe:
python3 -B firmware/agx/firmware/build.py \
  "$GLASS" "$ENGINE" "$PRIVATE/shaders-probe" "$PRIVATE/gpu-render-probe" --render-probe
python3 -B firmware/agx/firmware/build.py \
  "$GLASS" "$ENGINE" "$PRIVATE/shaders-probe" "$PRIVATE/gpu-depth-probe" --depth-probe

# Compute backend (default mode):
python3 -B firmware/agx/firmware/build.py \
  "$GLASS" "$ENGINE" "$PRIVATE/shaders-compute" "$PRIVATE/gpu-compute"
```

### 4.4 Attach `gpu.lib` to a Staged Graphics Overlay

Standalone attachment onto a staged overlay produced by
`Tools/LegacyCsm/graphics/overlay.py` in the verified Mu export.

```sh
python3 -B firmware/agx/firmware/attach.py \
  "$GRAPHICS_OVERLAY" "$GPU_LIB" "$PRIVATE/agx-overlay" \
  --target j516c --game-render --compare-groups
```

Use `--probe`, `--render-probe`, `--depth-probe`, `--compare`, or omit
`--game-render` for the compute profile to match the `gpu.json` receipt. In the
full desktop workflow, `firmware/desktop.py` (invoked by `firmware/prepare.py`)
calls `firmware/agx/firmware/attach.py` automatically with `--target j516c` and
the selected mode flags.

## 5. Pinned Artifact Digests

| Artifact | Pinned SHA-256 |
| --- | --- |
| `firmware/agx/firmware/platform.c` (for `agx_readback.py`) | `ff8e04f534326928dc17142022b9df588a3ac84a6d09f8bcc021d9918fd25f47` |
| `g9_render_bundle.h` (`--game --sampler`) | `1487e333e6bad134122658ac314cbd1a6e38879e16d0492751dffbb2711db86e` |
| `g9_render_bundle.h` (`--game`) | `c9fd09caf6dc0ce25fdb2424c2115c16f9136f73526031e6661018eff9c858ec` |
| `g9_render_bundle.h` (probe / depth-probe) | `9e76630aa03ab4de9c087f120f2df383453c127d4096c241abc9a21cb0cddc02` |
| `triangle.code` (compute) | `e2a170066e7b1265b67b93dd9b1287a73e012e3b0299e677583cc97bbf818fa9` |
| `usc.page` (compute) | `cd0ec53481cb7b759debb77a589313a80e8c9df20619c3ff30315b14b86829f1` |
| `loader.bin` (compute) | `7db36e1e5e78196c1901cd5acfb0dcf5d58903bb0c55b3f123ac6eb921d61a25` |
| `launch.bin` (compute) | `445e6a25beba3d1185a40f5ac14cd9eecc4e611344b4511caea833aa1795b3e4` |
