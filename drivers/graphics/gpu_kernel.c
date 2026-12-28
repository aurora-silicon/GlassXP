/* GlassXP NT5 kernel G9R1 bounded whitelist backend.
 *
 * - Runs synchronously at PASSIVE_LEVEL under caller's mutex (METHOD_BUFFERED).
 * - Host signature and chip/board admission are checked centrally by the bridge
 *   driver; this module verifies the live G9R1 hardware adapter (G9_MAGIC and
 *   G9_T6031) directly before admitting any session or mutating command.
 * - Zero silent CPU/comparator fallback, zero user-selected ports/addresses,
 *   zero dynamic kernel pool allocation, and zero x87/MMX/SSE instructions.
 */
#ifndef GXP_GPU_KERNEL_HOST_TEST
#include <ddk/ntddk.h>
#endif
#include "../../include/gxp.h"
#include "gxp_gpu_abi.h"
#include "gpu_kernel.h"

#include "protocol.h"
#include "draw_types.h"
#include "geometry.h"


/* Compile-time layout assertions against local graphics core geometry.h. */
typedef char gxp_k_chk_vp_size[(sizeof(G9Viewport) == 36u) ? 1 : -1];
typedef char gxp_k_chk_in_size[(sizeof(G9Input) == 13u * 4u) ? 1 : -1];
typedef char gxp_k_chk_prefix[(G9_PREFIX_WORDS == 35u) ? 1 : -1];
typedef char gxp_k_chk_light[(G9_LIGHT_WORDS == 56u) ? 1 : -1];
typedef char gxp_k_chk_vp_off[(__builtin_offsetof(G9Geometry, vp) == 26u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_off[(__builtin_offsetof(G9Geometry, light) == 35u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_nm[(__builtin_offsetof(G9NativeLight, normal_mat) == 4u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_br[(__builtin_offsetof(G9NativeLight, base_rgb) == 13u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_al[(__builtin_offsetof(G9NativeLight, alpha) == 16u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_ld[(__builtin_offsetof(G9NativeLight, light_dir) == 17u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_la[(__builtin_offsetof(G9NativeLight, light_amb) == 29u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_lf[(__builtin_offsetof(G9NativeLight, light_diff) == 41u * 4u) ? 1 : -1];
typedef char gxp_k_chk_lgt_pd[(__builtin_offsetof(G9NativeLight, pad) == 53u * 4u) ? 1 : -1];
typedef char gxp_k_chk_in_col[(__builtin_offsetof(G9Input, color) == 4u * 4u) ? 1 : -1];
typedef char gxp_k_chk_in_uv[(__builtin_offsetof(G9Input, uv) == 8u * 4u) ? 1 : -1];
typedef char gxp_k_chk_in_nrm[(__builtin_offsetof(G9Input, normal) == 10u * 4u) ? 1 : -1];

typedef struct {
    ULONG open;
    ULONG failed;
    ULONG width;
    ULONG height;
    ULONG stream;
    ULONG grouping;
    ULONG chain_supported;
    ULONG geometry;
    ULONG tex_bound;
    ULONG tex_w;
    ULONG tex_h;
    ULONG tex_levels;
    ULONG read_cursor;
    ULONG upload_active;
    ULONG upload_kind;
    ULONG upload_w;
    ULONG upload_h;
    ULONG upload_levels;
    ULONG upload_expected;
    ULONG upload_sent;
} GXP_GPU_STATE;

static GXP_GPU_STATE g_gpu;

/* Hardcoded whitelist of the five 32-bit G9R1 ports only. */
static ULONG gpu_in32(ULONG port) {
    return READ_PORT_ULONG((PULONG)(ULONG_PTR)port);
}

static VOID gpu_out32(ULONG port, ULONG val) {
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)port, val);
}

static VOID gpu_write_data(const ULONG *src, ULONG count) {
    if (count == 0u)
        return;
    if (g_gpu.stream != 0u) {
        WRITE_PORT_BUFFER_ULONG((PULONG)(ULONG_PTR)G9_DATA,
                                (PULONG)(ULONG_PTR)src,
                                count);
    } else {
        ULONG i;
        for (i = 0u; i < count; ++i)
            gpu_out32(G9_DATA, src[i]);
    }
}

static VOID gpu_read_data(ULONG *dst, ULONG count) {
    if (count == 0u)
        return;
    if (g_gpu.stream != 0u) {
        READ_PORT_BUFFER_ULONG((PULONG)(ULONG_PTR)G9_DATA, dst, count);
    } else {
        ULONG i;
        for (i = 0u; i < count; ++i)
            dst[i] = gpu_in32(G9_DATA);
    }
}

static VOID gpu_reset_upload_state(VOID) {
    g_gpu.upload_active = 0u;
    g_gpu.upload_kind = 0u;
    g_gpu.upload_w = 0u;
    g_gpu.upload_h = 0u;
    g_gpu.upload_levels = 0u;
    g_gpu.upload_expected = 0u;
    g_gpu.upload_sent = 0u;
}

static VOID gpu_reset_all_state(VOID) {
    volatile UCHAR *p = (volatile UCHAR *)&g_gpu;
    ULONG i;
    for (i = 0u; i < (ULONG)sizeof(g_gpu); ++i)
        p[i] = 0u;
    g_gpu.read_cursor = ~0u;
}

/* Read-only hardware identity check. Returns 1 only for live T6031 AGX. */
static ULONG gpu_check_live_hw(ULONG *out_magic, ULONG *out_adapter) {
    ULONG magic = gpu_in32(G9_BASE);
    ULONG adapter = 0u;
    if (magic == G9_MAGIC)
        adapter = gpu_in32(G9_ADAPTER);
    if (out_magic != NULL)
        *out_magic = magic;
    if (out_adapter != NULL)
        *out_adapter = adapter;
    return (magic == G9_MAGIC && adapter == G9_T6031) ? 1u : 0u;
}

static NTSTATUS gpu_require_live_hw(VOID) {
    ULONG magic = 0u;
    ULONG adapter = 0u;
    if (gpu_check_live_hw(&magic, &adapter) != 0u)
        return STATUS_SUCCESS;
    if (magic != G9_MAGIC)
        return STATUS_NO_SUCH_DEVICE;
    return STATUS_DEVICE_NOT_READY;
}

static ULONG gpu_read_timing_valid(VOID) {
    ULONG t = gpu_in32(G9_TIMING);
    ULONG hz = t >> 24;
    if ((hz == 60u || hz == 120u) && (t & 0x00ffffffu) <= 65536u)
        return t;
    return 0u;
}

static ULONG gpu_submit_status(ULONG op) {
    g_gpu.read_cursor = ~0u;
    gpu_out32(G9_BASE, op);
    return gpu_in32(G9_STATUS);
}

/* IEEE-754 binary32 bit bounds for pure-integer kernel validation (zero FPU). */
#define GXP_F32_1_00  0x3f800000u /* 1.0f */
#define GXP_F32_1_01  0x3f8147aeu /* 1.01f */
#define GXP_F32_32_0  0x42000000u /* 32.0f */
#define GXP_F32_1E12  0x5368d4a5u /* 1.0e12f */
#define GXP_F32_1E30  0x7149f2cau /* 1.0e30f */

static int gpu_f32_abs_le(ULONG bits, ULONG max_abs_bits) {
    return ((bits & 0x7fffffffu) <= max_abs_bits) ? 1 : 0;
}

static int gpu_f32_unit01(ULONG bits) {
    return (bits == 0x80000000u || bits <= GXP_F32_1_00) ? 1 : 0;
}

/* Pure-integer validation of G9Geometry prefix, optional G9NativeLight, and
 * all G9Input vertices (matching geometry_engine.h / geometry_light.h with
 * zero FPU usage). */
static int gpu_validate_geometry_words(const ULONG *w, ULONG word_count) {
    ULONG version, count, mode, flags, flat, color_or;
    ULONG mag_linear, min_linear, mip, levels;
    ULONG vp_w, vp_h, vp_fb_h, vp_cull, vp_ccw;
    LONG vp_x, vp_y;
    ULONG full_words, i, k;
    const ULONG *vw;

    if (word_count < G9_GEOMETRY_WORDS(1u) - G9_LIGHT_WORDS ||
        word_count > G9_GEOMETRY_WORDS(G9_MAX_VERTICES) ||
        word_count > G9_MAX_TEXELS) {
        return 0;
    }

    version    = w[0];
    count      = w[1];
    mode       = w[2];
    flags      = w[3];
    flat       = w[4];
    color_or   = w[5];
    mag_linear = w[6];
    min_linear = w[7];
    mip        = w[8];
    levels     = w[9];

    if (version != G9_GEOMETRY_V1 || count == 0u || count > G9_MAX_VERTICES)
        return 0;
    if (mode < G9_TRIANGLES || mode > G9_POLYGON)
        return 0;
    if (!G9_VALID_DRAW_FLAGS(flags) || (flags & G9_EFFECTS) != 0u)
        return 0;
    if (flat > 1u || mag_linear > 1u || min_linear > 1u || mip > 2u)
        return 0;
    if (color_or != 0u && color_or != 0x00ffffffu && color_or != 0xff000000u)
        return 0;

    if ((flags & G9_TEX) != 0u) {
        if (g_gpu.tex_bound == 0u || !G9_FITS_IMAGE(g_gpu.tex_w, g_gpu.tex_h))
            return 0;
        if (mip != 0u) {
            if (g_gpu.tex_levels == 0u || levels != g_gpu.tex_levels || levels > 11u)
                return 0;
        } else {
            if (g_gpu.tex_levels != 0u || levels != 0u)
                return 0;
        }
    } else {
        if ((flags & 224u) != 0u || levels != 0u || mip != 0u || color_or != 0u)
            return 0;
    }

    for (i = 10u; i < 26u; ++i) {
        if (!gpu_f32_abs_le(w[i], GXP_F32_1E12))
            return 0;
    }

    vp_x    = (LONG)w[26];
    vp_y    = (LONG)w[27];
    vp_w    = w[28];
    vp_h    = w[29];
    vp_fb_h = w[30];
    vp_cull = w[33];
    vp_ccw  = w[34];

    if (vp_x < 0 || vp_y < 0 || vp_w == 0u || vp_h == 0u)
        return 0;
    if (vp_w > g_gpu.width || vp_h > g_gpu.height || vp_fb_h != g_gpu.height)
        return 0;
    if ((ULONG)vp_x > g_gpu.width - vp_w || (ULONG)vp_y > g_gpu.height - vp_h)
        return 0;
    if (!gpu_f32_unit01(w[31]) || !gpu_f32_unit01(w[32]))
        return 0;
    if (vp_cull > 3u || vp_ccw > 1u)
        return 0;

    full_words = G9_GEOMETRY_WORDS(count);
    if (word_count == full_words) {
        const ULONG *lw = w + G9_PREFIX_WORDS;
        ULONG lcount = lw[2];
        if (lw[0] != 1u || lw[1] > 1u || lcount > G9_NATIVE_LIGHT_MAX ||
            lw[3] != 0u || lw[53] != 0u || lw[54] != 0u || lw[55] != 0u) {
            return 0;
        }
        for (i = 4u; i < 16u; ++i) {
            if (!gpu_f32_abs_le(lw[i], GXP_F32_1E30))
                return 0;
        }
        if (!gpu_f32_unit01(lw[16]))
            return 0;
        for (i = 0u; i < lcount; ++i) {
            for (k = 0u; k < 3u; ++k) {
                if (!gpu_f32_abs_le(lw[17u + i * 3u + k], GXP_F32_1_01) ||
                    !gpu_f32_abs_le(lw[29u + i * 3u + k], GXP_F32_1E30) ||
                    !gpu_f32_abs_le(lw[41u + i * 3u + k], GXP_F32_1E30)) {
                    return 0;
                }
            }
        }
        for (i = lcount; i < G9_NATIVE_LIGHT_MAX; ++i) {
            for (k = 0u; k < 3u; ++k) {
                if (lw[17u + i * 3u + k] != 0u ||
                    lw[29u + i * 3u + k] != 0u ||
                    lw[41u + i * 3u + k] != 0u) {
                    return 0;
                }
            }
        }
        vw = w + G9_PREFIX_WORDS + G9_LIGHT_WORDS;
    } else if (word_count == full_words - G9_LIGHT_WORDS) {
        vw = w + G9_PREFIX_WORDS;
    } else {
        return 0;
    }

    for (i = 0u; i < count; ++i) {
        const ULONG *v = vw + i * 13u;
        for (k = 0u; k < 4u; ++k) {
            if (!gpu_f32_abs_le(v[k], GXP_F32_1E12) ||
                !gpu_f32_abs_le(v[4u + k], GXP_F32_1E12)) {
                return 0;
            }
        }
        if (!gpu_f32_abs_le(v[8], GXP_F32_32_0) ||
            !gpu_f32_abs_le(v[9], GXP_F32_32_0)) {
            return 0;
        }
        for (k = 0u; k < 3u; ++k) {
            if (!gpu_f32_abs_le(v[10u + k], GXP_F32_1E12))
                return 0;
        }
    }

    return 1;
}

static NTSTATUS gpu_op_probe(ULONG input, PVOID buffer, ULONG output, PULONG written) {
    GXP_GPU_PROBE_RESP resp;
    ULONG magic = 0u;
    ULONG adapter = 0u;
    ULONG timing = 0u;
    ULONG flags = 0u;

    if (input != sizeof(GXP_GPU_REQ_HDR))
        return STATUS_INVALID_PARAMETER;
    if (output < sizeof(GXP_GPU_PROBE_RESP))
        return STATUS_BUFFER_TOO_SMALL;

    if (gpu_check_live_hw(&magic, &adapter) != 0u) {
        flags |= GXP_GPU_PROBE_MAGIC_OK | GXP_GPU_PROBE_HW_T6031;
        timing = gpu_read_timing_valid();
    } else if (magic == G9_MAGIC) {
        flags |= GXP_GPU_PROBE_MAGIC_OK;
        if (adapter == G9_COMPARATOR)
            flags |= GXP_GPU_PROBE_COMPARATOR;
        timing = gpu_read_timing_valid();
    }

    if (g_gpu.open != 0u) {
        flags |= GXP_GPU_PROBE_SESSION_OPEN;
        if (g_gpu.stream != 0u)
            flags |= GXP_GPU_PROBE_STREAM;
        if (g_gpu.grouping != 0u)
            flags |= GXP_GPU_PROBE_GROUPS;
        if (g_gpu.chain_supported != 0u)
            flags |= GXP_GPU_PROBE_CHAIN;
        if (g_gpu.geometry != 0u)
            flags |= GXP_GPU_PROBE_GEOMETRY;
    }

    resp.version = GXP_GPU_ABI_VERSION;
    resp.flags = flags;
    resp.magic = magic;
    resp.adapter = adapter;
    resp.timing = timing;
    resp.max_w = G9_MAX_W;
    resp.max_h = G9_MAX_H;
    resp.max_chunk_words = GXP_GPU_MAX_CHUNK_WORDS;

    *(GXP_GPU_PROBE_RESP *)buffer = resp;
    *written = (ULONG)sizeof(GXP_GPU_PROBE_RESP);
    return STATUS_SUCCESS;
}

static NTSTATUS gpu_op_open(const PVOID buffer, ULONG input, ULONG output, PULONG written) {
    GXP_GPU_OPEN_REQ req;
    GXP_GPU_OPEN_RESP resp;
    NTSTATUS hw_st;
    ULONG caps = 0u;

    if (input != sizeof(GXP_GPU_OPEN_REQ))
        return STATUS_INVALID_PARAMETER;
    if (output < sizeof(GXP_GPU_OPEN_RESP))
        return STATUS_BUFFER_TOO_SMALL;
    if (g_gpu.open != 0u)
        return STATUS_DEVICE_BUSY;

    req = *(const GXP_GPU_OPEN_REQ *)buffer;
    if (req.width == 0u || req.width > G9_MAX_W ||
        req.height == 0u || req.height > G9_MAX_H) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Fail closed before any port write if live T6031 hardware is absent. */
    hw_st = gpu_require_live_hw();
    if (!NT_SUCCESS(hw_st))
        return hw_st;

    /* Reset any stale partial packet left by a prior session before OPEN. */
    (void)gpu_submit_status(G9_CLOSE);
    gpu_out32(G9_DATA, req.width);
    gpu_out32(G9_DATA, req.height);
    if (gpu_submit_status(G9_OPEN) != 1u)
        return STATUS_IO_DEVICE_ERROR;

    gpu_reset_all_state();
    g_gpu.open = 1u;
    g_gpu.width = req.width;
    g_gpu.height = req.height;
    g_gpu.read_cursor = req.width * req.height;

    if (gpu_submit_status(G9_QUERY_STREAM) == G9_STREAM_V1) {
        g_gpu.stream = 1u;
        caps |= GXP_GPU_CAP_STREAM;
        if (gpu_submit_status(G9_ENABLE_GROUPS) == G9_GROUP_V1) {
            g_gpu.grouping = 1u;
            caps |= GXP_GPU_CAP_GROUPS | GXP_GPU_CAP_BATCH;
            if (gpu_submit_status(G9_QUERY_GEOMETRY) == G9_GEOMETRY_V1) {
                g_gpu.geometry = 1u;
                caps |= GXP_GPU_CAP_GEOMETRY;
            }
        }
    }
    if (gpu_submit_status(G9_QUERY_CHAIN) == G9_CHAIN_V1) {
        g_gpu.chain_supported = 1u;
        caps |= GXP_GPU_CAP_CHAIN;
    }
    caps |= GXP_GPU_CAP_LARGE_READ;

    resp.version = GXP_GPU_ABI_VERSION;
    resp.caps = caps;
    resp.adapter = G9_T6031;
    resp.width = g_gpu.width;
    resp.height = g_gpu.height;
    resp.max_chunk_words = GXP_GPU_MAX_CHUNK_WORDS;

    *(GXP_GPU_OPEN_RESP *)buffer = resp;
    *written = (ULONG)sizeof(GXP_GPU_OPEN_RESP);
    return STATUS_SUCCESS;
}

static NTSTATUS gpu_require_active_session(ULONG allow_upload) {
    NTSTATUS hw_st;

    if (g_gpu.open == 0u)
        return STATUS_INVALID_DEVICE_STATE;
    if (g_gpu.failed != 0u)
        return STATUS_IO_DEVICE_ERROR;
    if (allow_upload == 0u && g_gpu.upload_active != 0u)
        return STATUS_INVALID_DEVICE_STATE;

    hw_st = gpu_require_live_hw();
    if (!NT_SUCCESS(hw_st)) {
        g_gpu.failed = 1u;
        return hw_st;
    }
    return STATUS_SUCCESS;
}

static ULONG gpu_draw_op_words(ULONG op) {
    if (op == GXP_GPU_OP_DRAW)
        return 9u;
    if (op == GXP_GPU_OP_DRAW_EX)
        return 19u;
    if (op == GXP_GPU_OP_DRAW_FX)
        return 22u;
    return 0u;
}

static NTSTATUS gpu_validate_draw_words(ULONG op, const ULONG *w, ULONG count) {
    ULONG i;

    if (op == GXP_GPU_OP_DRAW) {
        if (count != 9u)
            return STATUS_INVALID_PARAMETER;
    } else if (op == GXP_GPU_OP_DRAW_EX || op == GXP_GPU_OP_DRAW_FX) {
        ULONG flags = w[9];
        if (!G9_VALID_DRAW_FLAGS(flags))
            return STATUS_INVALID_PARAMETER;
        if ((flags & G9_TEX) != 0u) {
            if (g_gpu.tex_bound == 0u)
                return STATUS_INVALID_DEVICE_STATE;
        } else if ((flags & 224u) != 0u) {
            return STATUS_INVALID_PARAMETER;
        }
        if (op == GXP_GPU_OP_DRAW_EX) {
            if (count != 19u || (flags & G9_EFFECTS) != 0u)
                return STATUS_INVALID_PARAMETER;
        } else {
            if (count != 22u || (flags & G9_EFFECTS) == 0u)
                return STATUS_INVALID_PARAMETER;
            if ((flags & G9_MIP_LINEAR) != 0u && !G9_VALID_MIP(w + 19, g_gpu.tex_levels))
                return STATUS_INVALID_PARAMETER;
            for (i = 0u; i < 3u; ++i) {
                if (!G9_VALID_FX(flags, w[19u + i]))
                    return STATUS_INVALID_PARAMETER;
            }
        }
        for (i = 10u; i < 19u; i += 3u) {
            if (w[i] > 65535u || w[i + 1u] > 65536u || w[i + 2u] > 65536u)
                return STATUS_INVALID_PARAMETER;
        }
    } else {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0u; i < 9u; i += 3u) {
        if (w[i] >= 2u * G9_POINT_BIAS || w[i + 1u] >= 2u * G9_POINT_BIAS)
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS gpu_emit_draw_words(ULONG op, const ULONG *w, ULONG count) {
    ULONG g9_op = (op == GXP_GPU_OP_DRAW) ? G9_DRAW :
                  (op == GXP_GPU_OP_DRAW_EX) ? G9_DRAW_EX : G9_DRAW_FX;

    gpu_write_data(w, count);
    if (gpu_submit_status(g9_op) != 1u) {
        g_gpu.failed = 1u;
        return STATUS_IO_DEVICE_ERROR;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS gpu_op_draw_common(ULONG op, const ULONG *w, ULONG count) {
    NTSTATUS st = gpu_validate_draw_words(op, w, count);
    if (!NT_SUCCESS(st))
        return st;
    return gpu_emit_draw_words(op, w, count);
}

VOID GxpGpuClose(VOID) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    if (g_gpu.open != 0u || g_gpu.upload_active != 0u) {
        if (gpu_in32(G9_BASE) == G9_MAGIC)
            (void)gpu_submit_status(G9_CLOSE);
    }
    gpu_reset_all_state();
}

NTSTATUS GxpGpu(PVOID buffer, ULONG input, ULONG output, PULONG written) {
    GXP_GPU_REQ_HDR hdr;
    NTSTATUS st;

    if (written == NULL)
        return STATUS_INVALID_PARAMETER;
    *written = 0u;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (buffer == NULL || input < sizeof(GXP_GPU_REQ_HDR))
        return STATUS_INVALID_PARAMETER;

    hdr = *(const GXP_GPU_REQ_HDR *)buffer;
    if (hdr.version != GXP_GPU_ABI_VERSION || hdr.flags != 0u || hdr.reserved != 0u)
        return STATUS_INVALID_PARAMETER;

    switch (hdr.op) {
    case GXP_GPU_OP_PROBE:
        return gpu_op_probe(input, buffer, output, written);

    case GXP_GPU_OP_OPEN:
        return gpu_op_open(buffer, input, output, written);

    case GXP_GPU_OP_CLOSE:
        if (input != sizeof(GXP_GPU_REQ_HDR))
            return STATUS_INVALID_PARAMETER;
        GxpGpuClose();
        return STATUS_SUCCESS;

    case GXP_GPU_OP_CLEAR: {
        GXP_GPU_CLEAR_REQ req;
        if (input != sizeof(GXP_GPU_CLEAR_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        req = *(const GXP_GPU_CLEAR_REQ *)buffer;
        gpu_out32(G9_DATA, req.argb);
        if (gpu_submit_status(G9_CLEAR) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_Z_CLEAR: {
        GXP_GPU_Z_CLEAR_REQ req;
        if (input != sizeof(GXP_GPU_Z_CLEAR_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        req = *(const GXP_GPU_Z_CLEAR_REQ *)buffer;
        if (req.depth > 65535u)
            return STATUS_INVALID_PARAMETER;
        gpu_out32(G9_DATA, req.depth);
        if (gpu_submit_status(G9_Z_CLEAR) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_DRAW: {
        const GXP_GPU_DRAW_REQ *req = (const GXP_GPU_DRAW_REQ *)buffer;
        if (input != sizeof(GXP_GPU_DRAW_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        return gpu_op_draw_common(GXP_GPU_OP_DRAW, req->words, 9u);
    }

    case GXP_GPU_OP_DRAW_EX: {
        const GXP_GPU_DRAW_EX_REQ *req = (const GXP_GPU_DRAW_EX_REQ *)buffer;
        if (input != sizeof(GXP_GPU_DRAW_EX_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        return gpu_op_draw_common(GXP_GPU_OP_DRAW_EX, req->words, 19u);
    }

    case GXP_GPU_OP_DRAW_FX: {
        const GXP_GPU_DRAW_FX_REQ *req = (const GXP_GPU_DRAW_FX_REQ *)buffer;
        if (input != sizeof(GXP_GPU_DRAW_FX_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        return gpu_op_draw_common(GXP_GPU_OP_DRAW_FX, req->words, 22u);
    }

    case GXP_GPU_OP_UPLOAD_BEGIN: {
        GXP_GPU_UPLOAD_BEGIN_REQ req;
        ULONG expected = 0u;
        ULONG levels = 0u;
        ULONG g9_op;

        if (input != sizeof(GXP_GPU_UPLOAD_BEGIN_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;

        req = *(const GXP_GPU_UPLOAD_BEGIN_REQ *)buffer;
        if (!G9_FITS_IMAGE(req.width, req.height))
            return STATUS_INVALID_PARAMETER;

        if (req.kind == GXP_GPU_UPLOAD_IMAGE) {
            expected = req.width * req.height;
            levels = 0u;
            g9_op = G9_UPLOAD;
        } else if (req.kind == GXP_GPU_UPLOAD_CHAIN) {
            unsigned n = 0u;
            if (g_gpu.chain_supported == 0u)
                return STATUS_NOT_SUPPORTED;
            expected = G9ChainWords(req.width, req.height, &n);
            if (expected == 0u)
                return STATUS_INVALID_PARAMETER;
            levels = (ULONG)n;
            g9_op = G9_UPLOAD_CHAIN;
        } else {
            return STATUS_INVALID_PARAMETER;
        }

        gpu_out32(G9_DATA, req.width);
        gpu_out32(G9_DATA, req.height);
        if (gpu_submit_status(g9_op) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }

        g_gpu.upload_active = 1u;
        g_gpu.upload_kind = req.kind;
        g_gpu.upload_w = req.width;
        g_gpu.upload_h = req.height;
        g_gpu.upload_levels = levels;
        g_gpu.upload_expected = expected;
        g_gpu.upload_sent = 0u;
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_UPLOAD_CHUNK: {
        GXP_GPU_UPLOAD_CHUNK_HDR req;
        const ULONG *payload;

        if (input < sizeof(GXP_GPU_UPLOAD_CHUNK_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(1u);
        if (!NT_SUCCESS(st))
            return st;
        if (g_gpu.upload_active == 0u)
            return STATUS_INVALID_DEVICE_STATE;

        req = *(const GXP_GPU_UPLOAD_CHUNK_HDR *)buffer;
        if (req.word_count == 0u || req.word_count > GXP_GPU_MAX_CHUNK_WORDS)
            return STATUS_INVALID_PARAMETER;
        if (input != (ULONG)sizeof(GXP_GPU_UPLOAD_CHUNK_HDR) + req.word_count * 4u)
            return STATUS_INVALID_PARAMETER;
        if (req.word_count > g_gpu.upload_expected - g_gpu.upload_sent)
            return STATUS_INVALID_PARAMETER;

        payload = (const ULONG *)((const UCHAR *)buffer + sizeof(GXP_GPU_UPLOAD_CHUNK_HDR));
        gpu_write_data(payload, req.word_count);
        g_gpu.upload_sent += req.word_count;
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_UPLOAD_ABORT: {
        if (input != sizeof(GXP_GPU_REQ_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(1u);
        if (!NT_SUCCESS(st))
            return st;
        if (g_gpu.upload_active != 0u) {
            /* Invalid doorbell 0 resets partial upload without closing surface. */
            (void)gpu_submit_status(0u);
            gpu_reset_upload_state();
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_BIND_TEXTURE: {
        if (input != sizeof(GXP_GPU_REQ_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(1u);
        if (!NT_SUCCESS(st))
            return st;
        if (g_gpu.upload_active == 0u || g_gpu.upload_sent != g_gpu.upload_expected)
            return STATUS_INVALID_DEVICE_STATE;

        if (gpu_submit_status(G9_BIND) != 1u) {
            gpu_reset_upload_state();
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        g_gpu.tex_bound = 1u;
        g_gpu.tex_w = g_gpu.upload_w;
        g_gpu.tex_h = g_gpu.upload_h;
        g_gpu.tex_levels = g_gpu.upload_levels;
        gpu_reset_upload_state();
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_TEXTURE_INLINE: {
        GXP_GPU_TEXTURE_INLINE_HDR req;
        const ULONG *payload;
        ULONG count;

        if (input < sizeof(GXP_GPU_TEXTURE_INLINE_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;

        req = *(const GXP_GPU_TEXTURE_INLINE_HDR *)buffer;
        if (!G9_FITS_IMAGE(req.width, req.height))
            return STATUS_INVALID_PARAMETER;
        count = req.width * req.height;
        if (count > GXP_GPU_MAX_CHUNK_WORDS)
            return STATUS_INVALID_PARAMETER;
        if (input != (ULONG)sizeof(GXP_GPU_TEXTURE_INLINE_HDR) + count * 4u)
            return STATUS_INVALID_PARAMETER;

        gpu_out32(G9_DATA, req.width);
        gpu_out32(G9_DATA, req.height);
        if (gpu_submit_status(G9_UPLOAD) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }

        payload = (const ULONG *)((const UCHAR *)buffer + sizeof(GXP_GPU_TEXTURE_INLINE_HDR));
        gpu_write_data(payload, count);

        if (gpu_submit_status(G9_BIND) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        g_gpu.tex_bound = 1u;
        g_gpu.tex_w = req.width;
        g_gpu.tex_h = req.height;
        g_gpu.tex_levels = 0u;
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_RECT_FILL: {
        GXP_GPU_RECT_REQ req;

        if (input != sizeof(GXP_GPU_RECT_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;

        req = *(const GXP_GPU_RECT_REQ *)buffer;
        if (req.w == 0u || req.h == 0u ||
            req.w > g_gpu.width || req.h > g_gpu.height ||
            req.x > g_gpu.width - req.w || req.y > g_gpu.height - req.h) {
            return STATUS_INVALID_PARAMETER;
        }

        {
            ULONG rwords[6];
            rwords[0] = req.x;
            rwords[1] = req.y;
            rwords[2] = req.w;
            rwords[3] = req.h;
            rwords[4] = req.argb;
            rwords[5] = G9_FILL_RECT;
            gpu_write_data(rwords, 6u);
        }
        if (gpu_submit_status(G9_RECT) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_RECT_COPY: {
        GXP_GPU_RECT_REQ req;

        if (input != sizeof(GXP_GPU_RECT_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(1u);
        if (!NT_SUCCESS(st))
            return st;
        if (g_gpu.upload_active == 0u ||
            g_gpu.upload_kind != GXP_GPU_UPLOAD_IMAGE ||
            g_gpu.upload_levels != 0u ||
            g_gpu.upload_sent != g_gpu.upload_expected) {
            return STATUS_INVALID_DEVICE_STATE;
        }

        req = *(const GXP_GPU_RECT_REQ *)buffer;
        if (req.w == 0u || req.h == 0u ||
            req.w > G9_TILE || req.h > G9_TILE ||
            req.w != g_gpu.upload_w || req.h != g_gpu.upload_h ||
            req.w > g_gpu.width || req.h > g_gpu.height ||
            req.x > g_gpu.width - req.w || req.y > g_gpu.height - req.h) {
            return STATUS_INVALID_PARAMETER;
        }

        {
            ULONG rwords[6];
            rwords[0] = req.x;
            rwords[1] = req.y;
            rwords[2] = req.w;
            rwords[3] = req.h;
            rwords[4] = req.argb;
            rwords[5] = G9_COPY_RECT;
            gpu_write_data(rwords, 6u);
        }
        gpu_reset_upload_state();
        if (gpu_submit_status(G9_RECT) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_RECT_COPY_INLINE: {
        GXP_GPU_RECT_REQ req;
        const ULONG *payload;
        ULONG count;

        if (input < sizeof(GXP_GPU_RECT_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;

        req = *(const GXP_GPU_RECT_REQ *)buffer;
        if (req.w == 0u || req.h == 0u ||
            req.w > G9_TILE || req.h > G9_TILE ||
            req.w > g_gpu.width || req.h > g_gpu.height ||
            req.x > g_gpu.width - req.w || req.y > g_gpu.height - req.h) {
            return STATUS_INVALID_PARAMETER;
        }
        count = req.w * req.h;
        if (count > GXP_GPU_MAX_CHUNK_WORDS)
            return STATUS_INVALID_PARAMETER;
        if (input != (ULONG)sizeof(GXP_GPU_RECT_REQ) + count * 4u)
            return STATUS_INVALID_PARAMETER;

        gpu_out32(G9_DATA, req.w);
        gpu_out32(G9_DATA, req.h);
        if (gpu_submit_status(G9_UPLOAD) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }

        payload = (const ULONG *)((const UCHAR *)buffer + sizeof(GXP_GPU_RECT_REQ));
        gpu_write_data(payload, count);

        {
            ULONG rwords[6];
            rwords[0] = req.x;
            rwords[1] = req.y;
            rwords[2] = req.w;
            rwords[3] = req.h;
            rwords[4] = req.argb;
            rwords[5] = G9_COPY_RECT;
            gpu_write_data(rwords, 6u);
        }
        if (gpu_submit_status(G9_RECT) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_READ_PIXELS: {
        GXP_GPU_READ_REQ req;
        ULONG total, pos;

        if (input != sizeof(GXP_GPU_READ_REQ))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;

        /* Copy input fields before writing pixels into METHOD_BUFFERED buffer. */
        req = *(const GXP_GPU_READ_REQ *)buffer;
        if (req.x >= g_gpu.width || req.y >= g_gpu.height ||
            req.count == 0u || req.count > GXP_GPU_MAX_READ_WORDS) {
            return STATUS_INVALID_PARAMETER;
        }
        total = g_gpu.width * g_gpu.height;
        pos = req.y * g_gpu.width + req.x;
        if (req.count > total - pos)
            return STATUS_INVALID_PARAMETER;
        if (output < req.count * 4u)
            return STATUS_BUFFER_TOO_SMALL;

        if (g_gpu.read_cursor != pos) {
            gpu_out32(G9_DATA, req.x);
            gpu_out32(G9_DATA, req.y);
            if (gpu_submit_status(G9_READ) != 1u) {
                g_gpu.failed = 1u;
                return STATUS_IO_DEVICE_ERROR;
            }
            g_gpu.read_cursor = pos;
        }

        gpu_read_data((ULONG *)buffer, req.count);
        g_gpu.read_cursor = pos + req.count;
        *written = req.count * 4u;
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_SHOW: {
        if (input != sizeof(GXP_GPU_REQ_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        if (gpu_submit_status(G9_SHOW) != 1u) {
            /* G9_SHOW legitimately returns 0 without failing the session when
             * a host lacks PresentFb; latch failure only if live HW dropped. */
            if (!NT_SUCCESS(gpu_require_live_hw()))
                g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_DRAIN: {
        if (input != sizeof(GXP_GPU_REQ_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        if (g_gpu.grouping == 0u)
            return STATUS_SUCCESS;
        if (gpu_submit_status(G9_DRAIN) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_GEOMETRY: {
        GXP_GPU_GEOMETRY_HDR req;
        const ULONG *payload;

        if (input < sizeof(GXP_GPU_GEOMETRY_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        if (g_gpu.geometry == 0u)
            return STATUS_NOT_SUPPORTED;

        req = *(const GXP_GPU_GEOMETRY_HDR *)buffer;
        if (req.word_count == 0u || req.word_count > GXP_GPU_MAX_CHUNK_WORDS)
            return STATUS_INVALID_PARAMETER;
        if (input != (ULONG)sizeof(GXP_GPU_GEOMETRY_HDR) + req.word_count * 4u)
            return STATUS_INVALID_PARAMETER;

        payload = (const ULONG *)((const UCHAR *)buffer + sizeof(GXP_GPU_GEOMETRY_HDR));
        if (!gpu_validate_geometry_words(payload, req.word_count))
            return STATUS_INVALID_PARAMETER;

        gpu_out32(G9_DATA, req.word_count);
        if (gpu_submit_status(G9_UPLOAD_GEOMETRY) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        gpu_write_data(payload, req.word_count);
        if (gpu_submit_status(G9_DRAW_GEOMETRY) != 1u) {
            g_gpu.failed = 1u;
            return STATUS_IO_DEVICE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    case GXP_GPU_OP_DRAW_BATCH: {
        GXP_GPU_DRAW_BATCH_HDR req;
        const ULONG *payload;
        ULONG payload_bytes, payload_words;
        ULONG i, off;

        if (input < sizeof(GXP_GPU_DRAW_BATCH_HDR))
            return STATUS_INVALID_PARAMETER;
        st = gpu_require_active_session(0u);
        if (!NT_SUCCESS(st))
            return st;
        if (g_gpu.grouping == 0u)
            return STATUS_NOT_SUPPORTED;

        req = *(const GXP_GPU_DRAW_BATCH_HDR *)buffer;
        if (req.draw_count == 0u || req.draw_count > GXP_GPU_MAX_BATCH_DRAWS ||
            (req.batch_flags & ~GXP_GPU_BATCH_FLAG_DRAIN) != 0u) {
            return STATUS_INVALID_PARAMETER;
        }

        payload_bytes = input - (ULONG)sizeof(GXP_GPU_DRAW_BATCH_HDR);
        if ((payload_bytes & 3u) != 0u)
            return STATUS_INVALID_PARAMETER;
        payload_words = payload_bytes >> 2;
        if (payload_words == 0u || payload_words > GXP_GPU_MAX_CHUNK_WORDS)
            return STATUS_INVALID_PARAMETER;

        payload = (const ULONG *)((const UCHAR *)buffer + sizeof(GXP_GPU_DRAW_BATCH_HDR));

        /* Pass 1: validate every record before touching any hardware port. */
        off = 0u;
        for (i = 0u; i < req.draw_count; ++i) {
            ULONG rec_op, rec_words;
            if (off >= payload_words)
                return STATUS_INVALID_PARAMETER;
            rec_op = payload[off];
            rec_words = gpu_draw_op_words(rec_op);
            if (rec_words == 0u || rec_words > payload_words - off - 1u)
                return STATUS_INVALID_PARAMETER;
            st = gpu_validate_draw_words(rec_op, payload + off + 1u, rec_words);
            if (!NT_SUCCESS(st))
                return st;
            off += 1u + rec_words;
        }
        if (off != payload_words)
            return STATUS_INVALID_PARAMETER;

        /* Pass 2: submit validated records in exact order. */
        off = 0u;
        for (i = 0u; i < req.draw_count; ++i) {
            ULONG rec_op = payload[off];
            ULONG rec_words = gpu_draw_op_words(rec_op);
            st = gpu_emit_draw_words(rec_op, payload + off + 1u, rec_words);
            if (!NT_SUCCESS(st))
                return st;
            off += 1u + rec_words;
        }

        if ((req.batch_flags & GXP_GPU_BATCH_FLAG_DRAIN) != 0u) {
            if (gpu_submit_status(G9_DRAIN) != 1u) {
                g_gpu.failed = 1u;
                return STATUS_IO_DEVICE_ERROR;
            }
        }
        return STATUS_SUCCESS;
    }

    default:
        return STATUS_INVALID_DEVICE_REQUEST;
    }
}
