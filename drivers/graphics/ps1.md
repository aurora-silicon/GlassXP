# GlassXP Shared SM1 Pixel Shader Bytecode Decoder (`gxp_ps1.h`)

Shared, bounded, freestanding C99 header used by both `drivers/d3d8` and
`drivers/d3d9` to decode and validate the narrow subset of Direct3D Shader Model
1 (`ps_1_1`, `ps_1_2`, `ps_1_3`) pixel shaders that GlassXP can execute honestly
without faking capability.

## Public Contract

```c
#include <stdint.h>

typedef enum {
    GXP_PS1_INVALID  = 0,
    GXP_PS1_DIFFUSE  = 1,
    GXP_PS1_TEXTURE  = 2,
    GXP_PS1_MODULATE = 3
} GxpPs1Mode;

static inline GxpPs1Mode gxp_ps1_decode(const void *code, unsigned *word_count);
```

- Requires only `#include <stdint.h>`; no libc or Win32 headers, no `memcpy`,
  safe under `-ffreestanding -fno-builtin -std=c99 -Wpedantic -Wall -Wextra -Werror -Wconversion -Wshadow`.
- Reads little-endian 32-bit tokens byte-by-byte through `const uint8_t *` to
  avoid strict-aliasing UB (`DWORD` vs `uint32_t`) and unaligned-access UB.
- On any failure: returns `GXP_PS1_INVALID` and sets `*word_count = 0` (when
  `word_count != NULL`).
- On success: returns `GXP_PS1_DIFFUSE`, `GXP_PS1_TEXTURE`, or
  `GXP_PS1_MODULATE`, and sets `*word_count` to the exact DWORD count of the
  shader stream from version token through `D3DSIO_END` (`0x0000FFFF`)
  inclusive (when `word_count != NULL`).

## Supported Versions & Exact Encodings

Accepted version tokens (word 0):

- `ps_1_1`: `0xFFFF0101u`
- `ps_1_2`: `0xFFFF0102u` (identical encoding and semantics for these instructions)
- `ps_1_3`: `0xFFFF0103u` (identical encoding and semantics for these instructions)

`ps_1_0` (`0xFFFF0100u`), `ps_1_4` (`0xFFFF0104u`, incompatible 2-operand
`texld`), `ps_2_0+`, and all vertex shader versions (`0xFFFE....`) are rejected.

Canonical DWORD token values:

| Token | Hex | Meaning |
|-------|-----|---------|
| `D3DSIO_MOV` | `0x00000001u` | `mov` (bit 31=0, coissue=0, SM1 reserved bits `[29:16]`=0) |
| `D3DSIO_MUL` | `0x00000005u` | `mul` (bit 31=0, coissue=0, SM1 reserved bits `[29:16]`=0) |
| `D3DSIO_TEX` | `0x00000042u` | `tex` (bit 31=0, coissue=0, SM1 reserved bits `[29:16]`=0) |
| `D3DSIO_COMMENT` | `0x0000FFFEu \| (n << 16)` | Bounded metadata comment (`bit 31=0`, `n` payload DWORDs) |
| `D3DSIO_END` | `0x0000FFFFu` | End of shader stream |
| `r0` (dst) | `0x800F0000u` | bit 31=1, `D3DSPR_TEMP(0)`, `D3DSP_WRITEMASK_ALL(0xF)`, dstmod=0, dstshift=0, reg=0 |
| `t0` (dst) | `0xB00F0000u` | bit 31=1, `D3DSPR_TEXTURE(3)`, `D3DSP_WRITEMASK_ALL(0xF)`, dstmod=0, dstshift=0, reg=0 |
| `v0` (src) | `0x90E40000u` | bit 31=1, `D3DSPR_INPUT(1)`, `D3DSP_NOSWIZZLE(0xE4)`, `D3DSPSM_NONE(0)`, reg=0 |
| `t0` (src) | `0xB0E40000u` | bit 31=1, `D3DSPR_TEXTURE(3)`, `D3DSP_NOSWIZZLE(0xE4)`, `D3DSPSM_NONE(0)`, reg=0 |

Exact minimal successful encodings (replace `0xFFFF0101u` with `0xFFFF0102u` or
`0xFFFF0103u` for `ps_1_2` / `ps_1_3`):

1. `GXP_PS1_DIFFUSE` (`mov r0, v0`, `word_count = 5`):
   `{ 0xFFFF0101u, 0x00000001u, 0x800F0000u, 0x90E40000u, 0x0000FFFFu }`
2. `GXP_PS1_TEXTURE` (`tex t0; mov r0, t0`, `word_count = 7`):
   `{ 0xFFFF0101u, 0x00000042u, 0xB00F0000u, 0x00000001u, 0x800F0000u, 0xB0E40000u, 0x0000FFFFu }`
3. `GXP_PS1_MODULATE` (`tex t0; mul r0, t0, v0`, `word_count = 8`):
   `{ 0xFFFF0101u, 0x00000042u, 0xB00F0000u, 0x00000005u, 0x800F0000u, 0xB0E40000u, 0x90E40000u, 0x0000FFFFu }`
4. `GXP_PS1_MODULATE` (`tex t0; mul r0, v0, t0`, `word_count = 8`):
   `{ 0xFFFF0101u, 0x00000042u, 0xB00F0000u, 0x00000005u, 0x800F0000u, 0x90E40000u, 0xB0E40000u, 0x0000FFFFu }`

Bounded `D3DSIO_COMMENT` tokens (such as `fxc` / `D3DXCompileShader` `CTAB`
blocks) are allowed between instructions, subject to `GXP_PS1_MAX_WORDS` (256
DWORDs total) and `GXP_PS1_MAX_COMMENTS` (8 comment blocks). Each comment block
adds `1 + n` to `*word_count`.

## Failure Modes Checked Before Implementation

1. **Null / stale output**: `code == NULL`, `word_count == NULL`, or pre-filled
   non-zero `*word_count` on failure must never crash or leave `*word_count`
   non-zero.
2. **Speculative reads & unbounded scanning**: Never pre-scan for `0x0000FFFF`.
   Reject invalid versions at word 0, unsupported opcodes at the opcode word,
   invalid destination operands before reading source operands, invalid `src0`
   before reading `src1`, and never read past `D3DSIO_END`.
3. **Comment overflow / DoS**: Reject bit-31 comment tokens (`0x8001FFFE`),
   oversized comment counts (`0x7FFFFFFE` or exceeding remaining word budget),
   excessive zero-length comment chains (`> GXP_PS1_MAX_COMMENTS`), and
   comment-only streams with no output instruction. Skip comment payload words
   directly so embedded `0x0000FFFF` payload words do not truncate decoding.
4. **Version & opcode precision**: Reject `ps_1_0`, `ps_1_4`, `ps_2_0`,
   `ps_3_0`, `vs_1_1`, `D3DSIO_NOP`, `D3DSIO_DEF`, `D3DSIO_DCL`, `D3DSIO_ADD`,
   `D3DSI_COISSUE`, SM2+ `D3DSI_INSTLENGTH` bits `[27:24]`, predication bit 28,
   `D3DSI_TEXLD_PROJECT` / `D3DSI_TEXLD_BIAS`, and non-canonical `D3DSIO_END`
   (non-zero upper 16 bits).
5. **Register token bit precision**: Reject missing bit 31 (`0x000F0000`,
   `0x300F0000`, `0x10E40000`, `0x30E40000`), wrong register types (`c0`,
   extended `oC0` with bits `[12:11]`), non-zero register indices (`r1`, `v1`,
   `t1`..`t3`), relative addressing bit 13, reserved bits `[15:14]`, zero or
   partial write masks (`.rgb`, `.a`, `0x0`), destination modifiers (`_sat`,
   `_pp`, `_centroid`), destination shifts (`_x2`, `_d2`, etc.), source
   modifiers (`-v0`, `1-v0`, `_bx2`, `_bias`, `_x2`, etc.), and any source
   swizzle other than `D3DSP_NOSWIZZLE` (`0xE4`, e.g. reject `.rrrr` `0x00` and
   `.aaaa` `0xFF`).
6. **Instruction ordering & completeness**: Reject empty shaders, `tex t0`
   alone, `mov r0, t0` or `mul r0, t0, v0` without prior `tex t0`, unused
   `tex t0` followed by `mov r0, v0`, duplicate `tex t0`, `tex t0` after `mov`,
   trailing extra instructions after `mov`/`mul`, and `mul r0, t0, t0` or
   `mul r0, v0, v0`.
7. **Freestanding / ABI portability**: Safe under unaligned `const void *`,
   `DWORD` (`unsigned long` on ILP32 MinGW) vs `uint32_t`, strict aliasing,
   `-fno-builtin`, `-std=c99 -Wpedantic`, `-Wconversion -Wshadow -Werror`, and
   ASan/UBSan.
