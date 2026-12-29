/*
 * G9XD3D.DLL - Original Glass9x Win32 i486 Direct3D 7 fixed-function
 * transform, lighting, clipping, viewport, and TL rasterization frontend
 * backed by G9XGPU.DLL.
 *
 * Exposes a real IDirect3DDevice7 COM vtable (49 stdcall slots matching the
 * Direct3D 7 ABI). Supports untransformed XYZ FVFs (including normals,
 * D3DLVERTEX/D3DVERTEX, and up to 8 2D UV sets), pre-transformed XYZRHW FVFs,
 * interleaved and strided indexed/non-indexed triangle draws, World/View/
 * Projection/Texture0 transforms (Set/Get/Multiply), arbitrary viewports and
 * depth ranges, exact D3D7 homogeneous 6-plane frustum + 6 user clip planes,
 * sub-viewport 2D clipping/clearing, 16-bit Z buffering with Z-bias, alpha
 * testing, alpha/additive/lightmap/depth-only blending, fixed-function
 * lighting (directional/point/spot, material color sources), single-stage
 * point/linear/nearest-mipmap textures (RGB565, A1R5G5B5, X1R5G5B5, A4R4G4B4,
 * 32-bit ARGB/XRGB), TEXTUREFACTOR and non-texture arg modifiers, camera-space
 * texgen, linear/exp/exp2/range vertex fog, state blocks, Load, and
 * ComputeSphereVisibility.
 * Unsupported features (lines/points, multi-texturing, trilinear mipmaps,
 * stencil, table fog, specular lighting, and vertex buffers) fail honestly
 * with explicit Direct3D/DirectDraw HRESULTs.
 */
#include "g9xd3d.h"
#include "g9xd3d_pipe.h"
#include "../g9xgpu.h"
#include "../rgb565.h"
#include "../sampling.h"

#define G9D3D_TEX_MAX_PITCH   65536u
#define G9D3D_MAX_STAGES      8u
#define G9D3D_MAX_PRIMS       65535u
#define G9D3D_MAX_MIP_LEVELS  9u
#define G9D3D_MIP_BANK_TEXELS 87381u
#define G9D3D_LIGHT_SLOTS     32u

enum {
    G9D3D_CSRC_WHITE        = 0u,
    G9D3D_CSRC_DIFFUSE      = 1u,
    G9D3D_CSRC_TFACTOR      = 2u,
    G9D3D_CSRC_DIFF_X_TF    = 3u,
    G9D3D_CSRC_TF_X_TF      = 4u
};

enum {
    G9D3D_ASRC_OPAQUE       = 0u,
    G9D3D_ASRC_ZERO         = 1u,
    G9D3D_ASRC_DIFFUSE      = 2u,
    G9D3D_ASRC_TFACTOR      = 3u,
    G9D3D_ASRC_DIFF_X_TF    = 4u,
    G9D3D_ASRC_TF_X_TF      = 5u
};

enum {
    G9D3D_TEXFMT_NONE     = 0u,
    G9D3D_TEXFMT_A8R8G8B8 = 1u,
    G9D3D_TEXFMT_X8R8G8B8 = 2u,
    G9D3D_TEXFMT_A8B8G8R8 = 3u,
    G9D3D_TEXFMT_X8B8G8R8 = 4u,
    G9D3D_TEXFMT_RGB565   = 5u,
    G9D3D_TEXFMT_A1R5G5B5 = 6u,
    G9D3D_TEXFMT_X1R5G5B5 = 7u,
    G9D3D_TEXFMT_A4R4G4B4 = 8u
};

typedef struct G9D3DTlVert {
    float sx;
    float sy;
    float sz;
    float rhw, fog;
    DWORD color;
    float tu;
    float tv;
} G9D3DTlVert;

typedef struct G9D3DXyzVert {
    float x;
    float y;
    float z;
    DWORD color;
    DWORD specular;
    float fog;
    float tu;
    float tv;
} G9D3DXyzVert;

typedef struct G9D3DVertexSource {
    const BYTE *interleaved;
    const D3DDRAWPRIMITIVESTRIDEDDATA *strided;
} G9D3DVertexSource;

typedef struct G9D3DDrawState {
    unsigned g9_flags;
    DWORD rgb_src;
    DWORD rgb_mod1;
    DWORD rgb_mod2;
    DWORD alpha_src;
    DWORD alpha_mod1;
    DWORD alpha_mod2;
    DWORD z_never;
} G9D3DDrawState;

typedef struct G9D3DTexGen {
    DWORD gen;
    DWORD idx;
    DWORD xform;
    double cam_normal[3][3];
    int has_cam_normal;
} G9D3DTexGen;

/* Compile-time ABI layout checks against <d3dtypes.h>, <ddraw.h>, and <g9xgpu.h>. */
typedef char g9d3d_chk_tlvertex_size[(sizeof(D3DTLVERTEX) == 32u) ? 1 : -1];
typedef char g9d3d_chk_tl_color_off[(__builtin_offsetof(D3DTLVERTEX, color) == 16u) ? 1 : -1];
typedef char g9d3d_chk_tl_spec_off[(__builtin_offsetof(D3DTLVERTEX, specular) == 20u) ? 1 : -1];
typedef char g9d3d_chk_tl_tu_off[(__builtin_offsetof(D3DTLVERTEX, tu) == 24u) ? 1 : -1];
typedef char g9d3d_chk_tl_tv_off[(__builtin_offsetof(D3DTLVERTEX, tv) == 28u) ? 1 : -1];
typedef char g9d3d_chk_vertex_size[(sizeof(D3DVERTEX) == 32u) ? 1 : -1];
typedef char g9d3d_chk_v_nx_off[(__builtin_offsetof(D3DVERTEX, nx) == 12u) ? 1 : -1];
typedef char g9d3d_chk_v_tu_off[(__builtin_offsetof(D3DVERTEX, tu) == 24u) ? 1 : -1];
typedef char g9d3d_chk_v_tv_off[(__builtin_offsetof(D3DVERTEX, tv) == 28u) ? 1 : -1];
typedef char g9d3d_chk_lvertex_size[(sizeof(D3DLVERTEX) == 32u) ? 1 : -1];
typedef char g9d3d_chk_lv_res_off[(__builtin_offsetof(D3DLVERTEX, dwReserved) == 12u) ? 1 : -1];
typedef char g9d3d_chk_lv_color_off[(__builtin_offsetof(D3DLVERTEX, color) == 16u) ? 1 : -1];
typedef char g9d3d_chk_lv_tu_off[(__builtin_offsetof(D3DLVERTEX, tu) == 24u) ? 1 : -1];
typedef char g9d3d_chk_matrix_size[(sizeof(D3DMATRIX) == 64u) ? 1 : -1];
typedef char g9d3d_chk_viewport7_size[(sizeof(D3DVIEWPORT7) == 24u) ? 1 : -1];
typedef char g9d3d_chk_g9vertex_size[(sizeof(G9Vertex) == 16u) ? 1 : -1];
typedef char g9d3d_chk_g9vertexex_size[(sizeof(G9VertexEx) == 24u) ? 1 : -1];
typedef char g9d3d_chk_ddpf_size[(sizeof(DDPIXELFORMAT) == 32u) ? 1 : -1];
#if defined(__i386__)
typedef char g9d3d_chk_ddsd2_size[(sizeof(DDSURFACEDESC2) == 124u) ? 1 : -1];
typedef char g9d3d_chk_vtbl_slots[(sizeof(IDirect3DDevice7Vtbl) == 49u * sizeof(void *)) ? 1 : -1];
#endif

typedef struct G9D3DDevice7 {
    IDirect3DDevice7 iface;
    volatile LONG refcount;
    DWORD active;
    DWORD in_scene;
    DWORD recording_sb;
    DWORD width;
    DWORD height;
    D3DVIEWPORT7 viewport;
    D3DMATRIX mat_world;
    D3DMATRIX mat_view;
    D3DMATRIX mat_proj;
    D3DMATRIX mat_tex0;
    D3DMATRIX mat_wv;
    D3DMATRIX mat_wvp;
    DWORD wvp_dirty;
    DWORD cull_mode;
    DWORD shade_mode;
    DWORD fill_mode;
    DWORD z_enable;
    DWORD z_write_enable;
    DWORD z_func;
    DWORD z_bias;
    DWORD alpha_blend_enable;
    DWORD alpha_test, alpha_ref, alpha_func;
    DWORD src_blend;
    DWORD dest_blend;
    DWORD clipping;
    DWORD clip_plane_enable;
    float clip_planes[G9D3D_MAX_CLIPPLANES][4];
    DWORD lighting, ambient, normalize, color_vertex;
    DWORD diffuse_source, ambient_source, emissive_source;
    D3DMATERIAL7 material;
    D3DLIGHT7 lights[G9D3D_LIGHT_SLOTS];
    DWORD defined, enabled;
    double to_light[G9D3D_LIGHT_SLOTS][3];
    double spot_inner[G9D3D_LIGHT_SLOTS], spot_outer[G9D3D_LIGHT_SLOTS];
    IDirectDrawSurface7 *tex0;
    DWORD tex0_w;
    DWORD tex0_h;
    DWORD tex0_has_alpha;
    DWORD tex0_bank;
    DWORD tex0_levels;
    DWORD tex0_gpu_level;
    DWORD tex0_mip_w[G9D3D_MAX_MIP_LEVELS];
    DWORD tex0_mip_h[G9D3D_MAX_MIP_LEVELS];
    DWORD tex0_mip_off[G9D3D_MAX_MIP_LEVELS];
    const void *tex0_mip_ptrs[G9D3D_MAX_MIP_LEVELS];
    DWORD tss_colorop;
    DWORD tss_colorarg1;
    DWORD tss_colorarg2;
    DWORD tss_alphaop;
    DWORD tss_alphaarg1;
    DWORD tss_alphaarg2;
    DWORD tss_texcoord_index;
    DWORD tss_address_u;
    DWORD tss_address_v;
    DWORD perspective, fog_enable, fog_color, fog_mode, range_fog;
    float fog_start, fog_end, fog_density;
    DWORD texture_factor;
    DWORD tss_magfilter;
    DWORD tss_minfilter;
    DWORD tss_mipfilter;
    DWORD tss_max_mip_level;
    float tss_mip_lod_bias;
    DWORD tss_tex_transform;
} G9D3DDevice7;

/* Non-zero initialized writable global guarantees a non-zero PE32 BaseOfData. */
static volatile DWORD g_data_anchor = 0x37443347u;

/* Scratch buffers in .bss so uploads and clipping never probe stack > 4 KiB. */
static unsigned g_tex_banks[2][G9D3D_MIP_BANK_TEXELS];
static G9D3DClipVert g_clip_a[G9D3D_CLIP_MAX_VERTS];
static G9D3DClipVert g_clip_b[G9D3D_CLIP_MAX_VERTS];
static G9D3DScreenVert g_scr_a[G9D3D_SCR_MAX_VERTS];
static G9D3DScreenVert g_scr_b[G9D3D_SCR_MAX_VERTS];

static const GUID g_iid_iunknown = G9D3D_IID_IUNKNOWN_INIT;
static const GUID g_iid_idirect3ddevice7 = G9D3D_IID_IDIRECT3DDEVICE7_INIT;
/* Original Glass9x D3D7 device identifier reported by GetCaps. */
static const GUID g_clsid_g9d3d7 = {
    0x47394433u, 0x4437u, 0x4739u,
    { 0x98u, 0x01u, 0x47u, 0x39u, 0x44u, 0x33u, 0x44u, 0x37u }
};

static G9D3DDevice7 g_device;
static const IDirect3DDevice7Vtbl g_device_vtbl;

static void zero_bytes(void *ptr, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    DWORD i;
    for (i = 0u; i < len; ++i) {
        p[i] = 0u;
    }
}

static void copy_bytes(void *dst, const void *src, DWORD len) {
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    DWORD i;
    for (i = 0u; i < len; ++i) {
        d[i] = s[i];
    }
}

static int guid_equal(const GUID *a, const GUID *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    DWORD i;
    for (i = 0u; i < (DWORD)sizeof(GUID); ++i) {
        if (pa[i] != pb[i]) {
            return 0;
        }
    }
    return 1;
}

/*
 * Exact i486 atomic add returning the new value. Avoids the Windows 95
 * InterlockedIncrement/InterlockedDecrement quirk where only the sign of
 * the return value is guaranteed.
 */
static ULONG atomic_add_u32(volatile LONG *ptr, LONG delta) {
#if defined(__i386__)
    LONG old_val = delta;
    __asm__ __volatile__(
        "lock xaddl %0, %1"
        : "+r"(old_val), "+m"(*ptr)
        :
        : "memory", "cc"
    );
    return (ULONG)(old_val + delta);
#else
    return (ULONG)__sync_add_and_fetch(ptr, delta);
#endif
}

static G9D3DDevice7 *device_from_iface(IDirect3DDevice7 *iface) {
    if (iface != &g_device.iface || g_device.active == 0u || g_device.refcount <= 0) {
        return NULL;
    }
    return &g_device;
}

#include "g9xd3d_lighting.h"
#include "g9xd3d_stateblock.h"

static int is_full_viewport(const G9D3DDevice7 *dev) {
    return (dev->viewport.dwX == 0u &&
            dev->viewport.dwY == 0u &&
            dev->viewport.dwWidth == dev->width &&
            dev->viewport.dwHeight == dev->height) ? 1 : 0;
}

static int ensure_wvp(G9D3DDevice7 *dev) {
    if (dev->wvp_dirty == 0u) {
        return g9d3d_mat_is_finite(&dev->mat_wvp) &&
               g9d3d_mat_is_finite(&dev->mat_wv);
    }
    if (!g9d3d_mat_mul(&dev->mat_wv, &dev->mat_world, &dev->mat_view)) {
        return 0;
    }
    if (!g9d3d_mat_mul(&dev->mat_wvp, &dev->mat_wv, &dev->mat_proj)) {
        return 0;
    }
    dev->wvp_dirty = 0u;
    return 1;
}

static void read_tl_vertex(
    const G9D3DVertexSource *src,
    DWORD index,
    const G9D3DFvfLayout *layout,
    DWORD uv_idx,
    G9D3DTlVert *out)
{
    const BYTE *p = src->interleaved + index * layout->stride;
    float pos[4];
    float uv[2];
    DWORD color = 0xFFFFFFFFu;

    copy_bytes(pos, p, 16u);
    out->sx = pos[0];
    out->sy = pos[1];
    out->sz = pos[2];
    out->rhw = pos[3];
    out->fog = layout->has_specular ? (float)p[layout->specular_off + 3u] / 255.0f : 1.0f;

    if (layout->has_diffuse != 0u) {
        copy_bytes(&color, p + layout->diffuse_off, 4u);
    }
    out->color = color;

    if (uv_idx < layout->tex_count) {
        copy_bytes(uv, p + layout->uv_off + uv_idx * 8u, 8u);
        out->tu = uv[0];
        out->tv = uv[1];
    } else {
        out->tu = 0.0f;
        out->tv = 0.0f;
    }
}

static int compute_xyz_uv(
    const G9D3DDevice7 *dev,
    const G9D3DTexGen *tg,
    const G9D3DXyzVert *v,
    const BYTE *normal_ptr,
    float raw_u,
    float raw_v,
    float *out_u,
    float *out_v)
{
    double in0 = 0.0, in1 = 0.0, in2 = 0.0;
    int is_3d = 0;

    if (tg->gen == D3DTSS_TCI_PASSTHRU) {
        in0 = (double)raw_u;
        in1 = (double)raw_v;
    } else {
        is_3d = 1;
        if (tg->gen == D3DTSS_TCI_CAMERASPACEPOSITION) {
            float eye[4];
            g9d3d_mat_transform_xyz(&dev->mat_wv, v->x, v->y, v->z, eye);
            if (!g9d3d_float_is_finite(eye[0]) || !g9d3d_float_is_finite(eye[1]) ||
                !g9d3d_float_is_finite(eye[2]) || !g9d3d_float_is_finite(eye[3])) {
                return 0;
            }
            if (eye[3] != 1.0f && eye[3] != 0.0f) {
                double invw = 1.0 / (double)eye[3];
                in0 = (double)eye[0] * invw;
                in1 = (double)eye[1] * invw;
                in2 = (double)eye[2] * invw;
            } else {
                in0 = (double)eye[0];
                in1 = (double)eye[1];
                in2 = (double)eye[2];
            }
        } else {
            float normal[3];
            double nc[3];
            unsigned k;
            if (!normal_ptr || !tg->has_cam_normal) {
                return 0;
            }
            copy_bytes(normal, normal_ptr, (DWORD)sizeof(normal));
            for (k = 0u; k < 3u; ++k) {
                if (!g9d3d_float_is_finite(normal[k])) {
                    return 0;
                }
            }
            for (k = 0u; k < 3u; ++k) {
                nc[k] = (double)normal[0] * tg->cam_normal[0][k] +
                        (double)normal[1] * tg->cam_normal[1][k] +
                        (double)normal[2] * tg->cam_normal[2][k];
            }
            if (tg->gen == D3DTSS_TCI_CAMERASPACENORMAL) {
                if (dev->normalize) {
                    double len = g9d3d_sqrt(nc[0] * nc[0] + nc[1] * nc[1] + nc[2] * nc[2]);
                    if (len > 0.0) {
                        nc[0] /= len; nc[1] /= len; nc[2] /= len;
                    }
                }
                in0 = nc[0];
                in1 = nc[1];
                in2 = nc[2];
            } else {
                /* D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR: R = E - 2*(E.N)*N */
                float eye[4];
                double e[3], elen, nlen, dot;
                g9d3d_mat_transform_xyz(&dev->mat_wv, v->x, v->y, v->z, eye);
                if (!g9d3d_float_is_finite(eye[0]) || !g9d3d_float_is_finite(eye[1]) ||
                    !g9d3d_float_is_finite(eye[2]) || !g9d3d_float_is_finite(eye[3])) {
                    return 0;
                }
                if (eye[3] != 1.0f && eye[3] != 0.0f) {
                    double invw = 1.0 / (double)eye[3];
                    e[0] = (double)eye[0] * invw;
                    e[1] = (double)eye[1] * invw;
                    e[2] = (double)eye[2] * invw;
                } else {
                    e[0] = (double)eye[0];
                    e[1] = (double)eye[1];
                    e[2] = (double)eye[2];
                }
                elen = g9d3d_sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
                if (elen > 0.0) {
                    e[0] /= elen; e[1] /= elen; e[2] /= elen;
                }
                nlen = g9d3d_sqrt(nc[0] * nc[0] + nc[1] * nc[1] + nc[2] * nc[2]);
                if (nlen > 0.0) {
                    nc[0] /= nlen; nc[1] /= nlen; nc[2] /= nlen;
                }
                dot = e[0] * nc[0] + e[1] * nc[1] + e[2] * nc[2];
                in0 = e[0] - 2.0 * dot * nc[0];
                in1 = e[1] - 2.0 * dot * nc[1];
                in2 = e[2] - 2.0 * dot * nc[2];
            }
        }
    }

    if (tg->xform == (DWORD)D3DTTFF_COUNT2) {
        const D3DMATRIX *m = &dev->mat_tex0;
        if (!is_3d) {
            /* Direct3D 7 pads 2D UVs to (u, v, 1.0, 0.0). */
            *out_u = (float)(in0 * (double)m->_11 + in1 * (double)m->_21 + (double)m->_31);
            *out_v = (float)(in0 * (double)m->_12 + in1 * (double)m->_22 + (double)m->_32);
        } else {
            /* Direct3D 7 pads 3D texgen coords to (x, y, z, 1.0). */
            *out_u = (float)(in0 * (double)m->_11 + in1 * (double)m->_21 +
                             in2 * (double)m->_31 + (double)m->_41);
            *out_v = (float)(in0 * (double)m->_12 + in1 * (double)m->_22 +
                             in2 * (double)m->_32 + (double)m->_42);
        }
    } else {
        *out_u = (float)in0;
        *out_v = (float)in1;
    }
    return 1;
}

static int read_xyz_vertex(
    const G9D3DDevice7 *dev,
    const G9D3DLighting *lit,
    const G9D3DTexGen *tg,
    const G9D3DVertexSource *src,
    DWORD index,
    const G9D3DFvfLayout *layout,
    G9D3DXyzVert *out)
{
    float pos[3];
    float uv[2];
    DWORD color = 0xFFFFFFFFu;
    DWORD spec = 0xFF000000u;
    const BYTE *normal_ptr = NULL;

    uv[0] = 0.0f;
    uv[1] = 0.0f;

    if (src->strided != NULL) {
        const D3DDRAWPRIMITIVESTRIDEDDATA *sd = src->strided;
        const BYTE *pos_ptr = (const BYTE *)sd->position.lpvData +
                              index * sd->position.dwStride;
        copy_bytes(pos, pos_ptr, 12u);
        if (layout->has_normal != 0u) {
            normal_ptr = (const BYTE *)sd->normal.lpvData + index * sd->normal.dwStride;
        }
        if (layout->has_diffuse != 0u) {
            const BYTE *col_ptr = (const BYTE *)sd->diffuse.lpvData +
                                  index * sd->diffuse.dwStride;
            copy_bytes(&color, col_ptr, 4u);
        }
        if (layout->has_specular != 0u) {
            const BYTE *sp_ptr = (const BYTE *)sd->specular.lpvData +
                                 index * sd->specular.dwStride;
            copy_bytes(&spec, sp_ptr, 4u);
        }
        if (tg != NULL && tg->gen == D3DTSS_TCI_PASSTHRU && tg->idx < layout->tex_count) {
            const BYTE *uv_ptr = (const BYTE *)sd->textureCoords[tg->idx].lpvData +
                                 index * sd->textureCoords[tg->idx].dwStride;
            copy_bytes(uv, uv_ptr, 8u);
        }
    } else {
        const BYTE *p = src->interleaved + index * layout->stride;
        copy_bytes(pos, p, 12u);
        if (layout->has_normal != 0u) {
            normal_ptr = p + layout->normal_off;
        }
        if (layout->has_diffuse != 0u) {
            copy_bytes(&color, p + layout->diffuse_off, 4u);
        }
        if (layout->has_specular != 0u) {
            copy_bytes(&spec, p + layout->specular_off, 4u);
        }
        if (tg != NULL && tg->gen == D3DTSS_TCI_PASSTHRU && tg->idx < layout->tex_count) {
            copy_bytes(uv, p + layout->uv_off + tg->idx * 8u, 8u);
        }
    }

    out->x = pos[0];
    out->y = pos[1];
    out->z = pos[2];
    out->color = color;
    out->specular = spec;
    out->fog = layout->has_specular ? (float)((spec >> 24) & 0xFFu) / 255.0f : 1.0f;

    if (tg != NULL) {
        if (!compute_xyz_uv(dev, tg, out, normal_ptr, uv[0], uv[1], &out->tu, &out->tv)) {
            return 0;
        }
    } else {
        out->tu = 0.0f;
        out->tv = 0.0f;
    }

    if (lit == NULL) {
        return 1;
    }
    return shade_xyz(lit, normal_ptr, layout->has_diffuse != 0u,
                     layout->has_specular != 0u, out);
}

static int validate_uv_pair(float tu, float tv) {
    if (!g9d3d_float_is_finite(tu) || !g9d3d_float_is_finite(tv)) {
        return 0;
    }
    if (tu < -G9D3D_UV_LIMIT || tu > G9D3D_UV_LIMIT ||
        tv < -G9D3D_UV_LIMIT || tv > G9D3D_UV_LIMIT) {
        return 0;
    }
    return 1;
}

static int validate_tl_vertex(const G9D3DTlVert *v, DWORD check_uv) {
    if (!g9d3d_float_is_finite(v->sx) || !g9d3d_float_is_finite(v->sy) ||
        !g9d3d_float_is_finite(v->sz) || !g9d3d_float_is_finite(v->rhw)) {
        return 0;
    }
    if (v->sx < -G9D3D_COORD_LIMIT || v->sx > G9D3D_COORD_LIMIT) {
        return 0;
    }
    if (v->sy < -G9D3D_COORD_LIMIT || v->sy > G9D3D_COORD_LIMIT) {
        return 0;
    }
    if (v->sz < 0.0f || v->sz > 1.0f) {
        return 0;
    }
    if (!(v->rhw > 0.0f)) {
        return 0;
    }
    if (check_uv != 0u && !validate_uv_pair(v->tu, v->tv)) {
        return 0;
    }
    return 1;
}

static int validate_xyz_vertex(
    const G9D3DDevice7 *dev,
    const G9D3DXyzVert *v,
    DWORD check_uv)
{
    float clip[4];
    if (!g9d3d_float_is_finite(v->x) ||
        !g9d3d_float_is_finite(v->y) ||
        !g9d3d_float_is_finite(v->z)) {
        return 0;
    }
    g9d3d_mat_transform_xyz(&dev->mat_wvp, v->x, v->y, v->z, clip);
    if (!g9d3d_float_is_finite(clip[0]) || !g9d3d_float_is_finite(clip[1]) ||
        !g9d3d_float_is_finite(clip[2]) || !g9d3d_float_is_finite(clip[3])) {
        return 0;
    }
    if (check_uv != 0u && !validate_uv_pair(v->tu, v->tv)) {
        return 0;
    }
    return 1;
}

static unsigned opaque_argb(D3DCOLOR c) {
    return 0xFF000000u | ((unsigned)c & 0x00FFFFFFu);
}

static unsigned apply_arg_mods(unsigned argb, DWORD mods) {
    unsigned a = (argb >> 24) & 255u;
    unsigned r = (argb >> 16) & 255u;
    unsigned g = (argb >> 8) & 255u;
    unsigned b = argb & 255u;
    if ((mods & D3DTA_ALPHAREPLICATE) != 0u) {
        r = a;
        g = a;
        b = a;
    }
    if ((mods & D3DTA_COMPLEMENT) != 0u) {
        a = 255u - a;
        r = 255u - r;
        g = 255u - g;
        b = 255u - b;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static unsigned mul_rgb_u8(unsigned a, unsigned b) {
    unsigned r = (((a >> 16) & 255u) * ((b >> 16) & 255u) + 127u) / 255u;
    unsigned g = (((a >> 8) & 255u) * ((b >> 8) & 255u) + 127u) / 255u;
    unsigned bl = ((a & 255u) * (b & 255u) + 127u) / 255u;
    return (r << 16) | (g << 8) | bl;
}

static unsigned format_vertex_argb(
    const G9D3DDevice7 *dev,
    const G9D3DDrawState *state,
    D3DCOLOR c)
{
    unsigned rgb;
    unsigned alpha;
    unsigned diff = (unsigned)c;
    unsigned tf = (unsigned)dev->texture_factor;

    switch (state->rgb_src) {
    case G9D3D_CSRC_WHITE:
        rgb = 0x00FFFFFFu;
        break;
    case G9D3D_CSRC_TFACTOR:
        rgb = apply_arg_mods(tf, state->rgb_mod1) & 0x00FFFFFFu;
        break;
    case G9D3D_CSRC_DIFF_X_TF:
        rgb = mul_rgb_u8(apply_arg_mods(diff, state->rgb_mod1),
                         apply_arg_mods(tf, state->rgb_mod2));
        break;
    case G9D3D_CSRC_TF_X_TF:
        rgb = mul_rgb_u8(apply_arg_mods(tf, state->rgb_mod1),
                         apply_arg_mods(tf, state->rgb_mod2));
        break;
    default:
        rgb = apply_arg_mods(diff, state->rgb_mod1) & 0x00FFFFFFu;
        break;
    }

    switch (state->alpha_src) {
    case G9D3D_ASRC_ZERO:
        alpha = 0u;
        break;
    case G9D3D_ASRC_DIFFUSE:
        alpha = (apply_arg_mods(diff, state->alpha_mod1) >> 24) & 255u;
        break;
    case G9D3D_ASRC_TFACTOR:
        alpha = (apply_arg_mods(tf, state->alpha_mod1) >> 24) & 255u;
        break;
    case G9D3D_ASRC_DIFF_X_TF: {
        unsigned a1 = (apply_arg_mods(diff, state->alpha_mod1) >> 24) & 255u;
        unsigned a2 = (apply_arg_mods(tf, state->alpha_mod2) >> 24) & 255u;
        alpha = (a1 * a2 + 127u) / 255u;
        break;
    }
    case G9D3D_ASRC_TF_X_TF: {
        unsigned a1 = (apply_arg_mods(tf, state->alpha_mod1) >> 24) & 255u;
        unsigned a2 = (apply_arg_mods(tf, state->alpha_mod2) >> 24) & 255u;
        alpha = (a1 * a2 + 127u) / 255u;
        break;
    }
    default:
        alpha = 255u;
        break;
    }

    return (alpha << 24) | rgb;
}

static HRESULT validate_tex_arg(DWORD arg) {
    DWORD sel = arg & (DWORD)D3DTA_SELECTMASK;
    DWORD mods = arg & ~(DWORD)D3DTA_SELECTMASK;

    if ((mods & ~(DWORD)(D3DTA_COMPLEMENT | D3DTA_ALPHAREPLICATE)) != 0u ||
        sel > (DWORD)D3DTA_SPECULAR) {
        return DDERR_INVALIDPARAMS;
    }
    if (sel == (DWORD)D3DTA_SPECULAR) {
        return DDERR_UNSUPPORTED;
    }
    if (sel == (DWORD)D3DTA_TEXTURE && mods != 0u) {
        return DDERR_UNSUPPORTED;
    }
    return D3D_OK;
}

static HRESULT validate_tex_op(DWORD op) {
    if (op == (DWORD)D3DTOP_DISABLE || op == (DWORD)D3DTOP_SELECTARG1 ||
        op == (DWORD)D3DTOP_SELECTARG2 || op == (DWORD)D3DTOP_MODULATE) {
        return D3D_OK;
    }
    if (op >= (DWORD)D3DTOP_DISABLE && op <= (DWORD)D3DTOP_DOTPRODUCT3) {
        return DDERR_UNSUPPORTED;
    }
    return DDERR_INVALIDPARAMS;
}

static HRESULT validate_tex_address(DWORD addr) {
    if (addr == (DWORD)D3DTADDRESS_WRAP || addr == (DWORD)D3DTADDRESS_CLAMP) {
        return D3D_OK;
    }
    if (addr == (DWORD)D3DTADDRESS_MIRROR || addr == (DWORD)D3DTADDRESS_BORDER) {
        return DDERR_UNSUPPORTED;
    }
    return DDERR_INVALIDPARAMS;
}

static DWORD classify_tex_pixel_format(const DDPIXELFORMAT *pf) {
    DWORD flags;
    DWORD has_alpha;

    if (pf->dwSize != 0u && pf->dwSize != (DWORD)sizeof(DDPIXELFORMAT)) {
        return G9D3D_TEXFMT_NONE;
    }
    if (g9_is565(pf)) return G9D3D_TEXFMT_RGB565;
    flags = pf->dwFlags;
    if ((flags & DDPF_RGB) == 0u ||
        (flags & ~(DWORD)(DDPF_RGB | DDPF_ALPHAPIXELS)) != 0u) {
        return G9D3D_TEXFMT_NONE;
    }
    has_alpha = ((flags & DDPF_ALPHAPIXELS) != 0u) ? 1u : 0u;

    if (pf->dwRGBBitCount == 16u) {
        if (pf->dwRBitMask == 0x7C00u &&
            pf->dwGBitMask == 0x03E0u &&
            pf->dwBBitMask == 0x001Fu) {
            if (has_alpha != 0u) {
                return (pf->dwRGBAlphaBitMask == 0x8000u)
                    ? G9D3D_TEXFMT_A1R5G5B5 : G9D3D_TEXFMT_NONE;
            }
            return (pf->dwRGBAlphaBitMask == 0u)
                ? G9D3D_TEXFMT_X1R5G5B5 : G9D3D_TEXFMT_NONE;
        }
        if (has_alpha != 0u &&
            pf->dwRBitMask == 0x0F00u &&
            pf->dwGBitMask == 0x00F0u &&
            pf->dwBBitMask == 0x000Fu &&
            pf->dwRGBAlphaBitMask == 0xF000u) {
            return G9D3D_TEXFMT_A4R4G4B4;
        }
        return G9D3D_TEXFMT_NONE;
    }

    if (pf->dwRGBBitCount != 32u) {
        return G9D3D_TEXFMT_NONE;
    }

    if (pf->dwRBitMask == 0x00FF0000u &&
        pf->dwGBitMask == 0x0000FF00u &&
        pf->dwBBitMask == 0x000000FFu) {
        if (has_alpha != 0u) {
            return (pf->dwRGBAlphaBitMask == 0xFF000000u)
                ? G9D3D_TEXFMT_A8R8G8B8 : G9D3D_TEXFMT_NONE;
        }
        return G9D3D_TEXFMT_X8R8G8B8;
    }

    if (pf->dwRBitMask == 0x000000FFu &&
        pf->dwGBitMask == 0x0000FF00u &&
        pf->dwBBitMask == 0x00FF0000u) {
        if (has_alpha != 0u) {
            return (pf->dwRGBAlphaBitMask == 0xFF000000u)
                ? G9D3D_TEXFMT_A8B8G8R8 : G9D3D_TEXFMT_NONE;
        }
        return G9D3D_TEXFMT_X8B8G8R8;
    }

    return G9D3D_TEXFMT_NONE;
}

static DWORD tex_fmt_bpp(DWORD fmt) {
    return (fmt >= G9D3D_TEXFMT_RGB565) ? 2u : 4u;
}

static DWORD tex_fmt_has_alpha(DWORD fmt) {
    return (fmt == G9D3D_TEXFMT_A8R8G8B8 || fmt == G9D3D_TEXFMT_A8B8G8R8 ||
            fmt == G9D3D_TEXFMT_A1R5G5B5 || fmt == G9D3D_TEXFMT_A4R4G4B4) ? 1u : 0u;
}

static unsigned unpack_tex_pixel(DWORD fmt, const BYTE *p) {
    if (fmt >= G9D3D_TEXFMT_RGB565) {
        unsigned w16 = (unsigned)p[0] | ((unsigned)p[1] << 8);
        if (fmt == G9D3D_TEXFMT_RGB565) {
            return g9_unpack565(w16);
        }
        if (fmt == G9D3D_TEXFMT_A4R4G4B4) {
            unsigned a = ((w16 >> 12) & 15u) * 17u;
            unsigned r = ((w16 >> 8) & 15u) * 17u;
            unsigned g = ((w16 >> 4) & 15u) * 17u;
            unsigned b = (w16 & 15u) * 17u;
            return (a << 24) | (r << 16) | (g << 8) | b;
        }
        {
            unsigned a = (fmt == G9D3D_TEXFMT_A1R5G5B5 && (w16 & 0x8000u) == 0u) ? 0u : 255u;
            unsigned r = (((w16 >> 10) & 31u) * 255u + 15u) / 31u;
            unsigned g = (((w16 >> 5) & 31u) * 255u + 15u) / 31u;
            unsigned b = ((w16 & 31u) * 255u + 15u) / 31u;
            return (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    {
        unsigned px = (unsigned)p[0] |
                      ((unsigned)p[1] << 8) |
                      ((unsigned)p[2] << 16) |
                      ((unsigned)p[3] << 24);
        if (fmt == G9D3D_TEXFMT_A8R8G8B8) {
            return px;
        }
        if (fmt == G9D3D_TEXFMT_X8R8G8B8) {
            return 0xFF000000u | (px & 0x00FFFFFFu);
        }
        if (fmt == G9D3D_TEXFMT_A8B8G8R8) {
            return (px & 0xFF00FF00u) |
                   ((px & 0x000000FFu) << 16) |
                   ((px & 0x00FF0000u) >> 16);
        }
        return 0xFF000000u |
               (px & 0x0000FF00u) |
               ((px & 0x000000FFu) << 16) |
               ((px & 0x00FF0000u) >> 16);
    }
}

typedef struct G9D3DChanPlan {
    DWORD uses_tex;
    DWORD src;   /* G9D3D_CSRC_* */
    DWORD mod1;
    DWORD mod2;
} G9D3DChanPlan;

static int arg_kind(DWORD arg) {
    DWORD sel = arg & (DWORD)D3DTA_SELECTMASK;
    if (sel == (DWORD)D3DTA_TEXTURE) return 2;
    if (sel == (DWORD)D3DTA_TFACTOR) return 1;
    if (sel == (DWORD)D3DTA_DIFFUSE || sel == (DWORD)D3DTA_CURRENT) return 0;
    return -1;
}

static HRESULT plan_stage_channel(
    DWORD op,
    DWORD arg1,
    DWORD arg2,
    int tex_bound,
    int is_alpha,
    G9D3DChanPlan *out)
{
    HRESULT bad_arg = is_alpha ? D3DERR_UNSUPPORTEDALPHAARG : D3DERR_UNSUPPORTEDCOLORARG;
    HRESULT bad_op = is_alpha ? D3DERR_UNSUPPORTEDALPHAOPERATION : D3DERR_UNSUPPORTEDCOLOROPERATION;

    out->uses_tex = 0u;
    out->src = G9D3D_CSRC_DIFFUSE;
    out->mod1 = 0u;
    out->mod2 = 0u;

    if (op == (DWORD)D3DTOP_DISABLE) {
        return D3D_OK;
    }

    if (op == (DWORD)D3DTOP_SELECTARG1 || op == (DWORD)D3DTOP_SELECTARG2) {
        DWORD a = (op == (DWORD)D3DTOP_SELECTARG1) ? arg1 : arg2;
        DWORD mods = a & ~(DWORD)D3DTA_SELECTMASK;
        int k = arg_kind(a);
        if (k < 0) return bad_arg;
        if (k == 2) {
            if (mods != 0u) return bad_arg;
            if (tex_bound) {
                out->uses_tex = 1u;
                out->src = G9D3D_CSRC_WHITE;
            } else {
                out->uses_tex = 0u;
                out->src = G9D3D_CSRC_DIFFUSE;
            }
            return D3D_OK;
        }
        out->src = (k == 1) ? G9D3D_CSRC_TFACTOR : G9D3D_CSRC_DIFFUSE;
        out->mod1 = mods;
        return D3D_OK;
    }

    if (op == (DWORD)D3DTOP_MODULATE) {
        int k1 = arg_kind(arg1);
        int k2 = arg_kind(arg2);
        DWORD m1 = arg1 & ~(DWORD)D3DTA_SELECTMASK;
        DWORD m2 = arg2 & ~(DWORD)D3DTA_SELECTMASK;
        if (k1 < 0 || k2 < 0) return bad_arg;
        if ((k1 == 2 && m1 != 0u) || (k2 == 2 && m2 != 0u)) return bad_arg;

        if (k1 == 2 && k2 == 2) return bad_arg;
        if (k1 == 0 && k2 == 0) return bad_arg;

        if (k1 == 2 || k2 == 2) {
            int other_k = (k1 == 2) ? k2 : k1;
            DWORD other_m = (k1 == 2) ? m2 : m1;
            out->uses_tex = tex_bound ? 1u : 0u;
            out->src = (other_k == 1) ? G9D3D_CSRC_TFACTOR : G9D3D_CSRC_DIFFUSE;
            out->mod1 = other_m;
            return D3D_OK;
        }
        if (k1 == 1 && k2 == 1) {
            out->src = G9D3D_CSRC_TF_X_TF;
            out->mod1 = m1;
            out->mod2 = m2;
            return D3D_OK;
        }
        /* DIFFUSE * TFACTOR */
        out->src = G9D3D_CSRC_DIFF_X_TF;
        out->mod1 = (k1 == 0) ? m1 : m2;
        out->mod2 = (k1 == 1) ? m1 : m2;
        return D3D_OK;
    }

    return bad_op;
}

static DWORD map_alpha_src(DWORD csrc) {
    switch (csrc) {
    case G9D3D_CSRC_DIFFUSE:   return G9D3D_ASRC_DIFFUSE;
    case G9D3D_CSRC_TFACTOR:   return G9D3D_ASRC_TFACTOR;
    case G9D3D_CSRC_DIFF_X_TF: return G9D3D_ASRC_DIFF_X_TF;
    case G9D3D_CSRC_TF_X_TF:   return G9D3D_ASRC_TF_X_TF;
    default:                   return G9D3D_ASRC_OPAQUE;
    }
}

static HRESULT resolve_draw_state(const G9D3DDevice7 *dev, G9D3DDrawState *out) {
    unsigned flags = 0u;
    DWORD z_never = 0u;
    DWORD blend_active = 0u;
    int zero_one_depth = 0;
    int tex_bound = (dev->tex0 != NULL) ? 1 : 0;
    G9D3DChanPlan cp, ap;
    HRESULT hr;

    zero_bytes(out, (DWORD)sizeof(*out));
    out->rgb_src = G9D3D_CSRC_DIFFUSE;
    out->alpha_src = G9D3D_ASRC_OPAQUE;

    if (dev->z_enable == D3DZB_TRUE) {
        if (dev->z_func == (DWORD)D3DCMP_NEVER) {
            z_never = 1u;
        } else {
            if (dev->z_func != (DWORD)D3DCMP_ALWAYS) {
                flags |= G9_ZCOMPARE(dev->z_func - (DWORD)D3DCMP_NEVER);
            }
            /* D3DCMP_ALWAYS omits G9_ZTEST so every pixel passes. */
            if (dev->z_write_enable != 0u) {
                flags |= G9_ZWRITE;
            }
        }
    }

    if (dev->alpha_blend_enable != 0u) {
        if (dev->src_blend == (DWORD)D3DBLEND_BOTHSRCALPHA ||
            (dev->src_blend == (DWORD)D3DBLEND_SRCALPHA &&
             dev->dest_blend == (DWORD)D3DBLEND_INVSRCALPHA)) {
            flags |= G9_BLEND;
            blend_active = 1u;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ONE &&
                   dev->dest_blend == (DWORD)D3DBLEND_ONE) {
            flags |= G9_ADD;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ZERO &&
                   dev->dest_blend == (DWORD)D3DBLEND_INVSRCCOLOR) {
            flags |= G9_INV_SRC_COLOR;
        } else if ((dev->src_blend == (DWORD)D3DBLEND_ZERO &&
                    dev->dest_blend == (DWORD)D3DBLEND_SRCCOLOR) ||
                   (dev->src_blend == (DWORD)D3DBLEND_DESTCOLOR &&
                    dev->dest_blend == (DWORD)D3DBLEND_ZERO)) {
            flags |= G9_MULTIPLY;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ZERO &&
                   dev->dest_blend == (DWORD)D3DBLEND_ONE) {
            if (dev->alpha_test != 0u) {
                return DDERR_UNSUPPORTED;
            }
            flags |= G9_BLEND;
            zero_one_depth = 1;
        } else if (dev->src_blend == (DWORD)D3DBLEND_ONE &&
                   dev->dest_blend == (DWORD)D3DBLEND_ZERO) {
            /* Standard D3D7 default blend pair: exact opaque overwrite. */
            blend_active = 0u;
        } else {
            return DDERR_UNSUPPORTED;
        }
    }

    if (dev->tss_colorop == (DWORD)D3DTOP_DISABLE) {
        cp.uses_tex = 0u; cp.src = G9D3D_CSRC_DIFFUSE; cp.mod1 = 0u; cp.mod2 = 0u;
        ap.uses_tex = 0u; ap.src = G9D3D_CSRC_DIFFUSE; ap.mod1 = 0u; ap.mod2 = 0u;
    } else {
        hr = plan_stage_channel(dev->tss_colorop, dev->tss_colorarg1, dev->tss_colorarg2,
                                tex_bound, 0, &cp);
        if (FAILED(hr)) return hr;
        hr = plan_stage_channel(dev->tss_alphaop, dev->tss_alphaarg1, dev->tss_alphaarg2,
                                tex_bound, 1, &ap);
        if (FAILED(hr)) return hr;
    }

    if (dev->alpha_test != 0u) {
        flags |= G9_ALPHA(dev->alpha_func - (DWORD)D3DCMP_NEVER, dev->alpha_ref);
    }

    if (zero_one_depth) {
        out->g9_flags = flags;
        out->rgb_src = G9D3D_CSRC_WHITE;
        out->alpha_src = G9D3D_ASRC_ZERO;
        out->z_never = z_never;
        return D3D_OK;
    }

    {
        /* Preserve the combiner alpha even with blending disabled. */
        int needs_alpha = (dev->alpha_test != 0u || blend_active != 0u) ? 1 : 0;

        if (cp.uses_tex == 0u) {
            if (needs_alpha && ap.uses_tex != 0u) {
                return D3DERR_UNSUPPORTEDALPHAOPERATION;
            }
            out->rgb_src = cp.src;
            out->rgb_mod1 = cp.mod1;
            out->rgb_mod2 = cp.mod2;
            if (needs_alpha) {
                out->alpha_src = map_alpha_src(ap.src);
                out->alpha_mod1 = ap.mod1;
                out->alpha_mod2 = ap.mod2;
            } else {
                out->alpha_src = G9D3D_ASRC_OPAQUE;
            }
        } else {
            flags |= G9_TEX;
            if (cp.src == G9D3D_CSRC_WHITE) {
                if (!needs_alpha || (ap.uses_tex != 0u && ap.src == G9D3D_CSRC_WHITE)) {
                    flags |= G9_REPLACE;
                    out->rgb_src = G9D3D_CSRC_WHITE;
                    out->alpha_src = G9D3D_ASRC_OPAQUE;
                } else if (ap.uses_tex != 0u || dev->tex0_has_alpha == 0u) {
                    out->rgb_src = G9D3D_CSRC_WHITE;
                    out->alpha_src = map_alpha_src(ap.src);
                    out->alpha_mod1 = ap.mod1;
                    out->alpha_mod2 = ap.mod2;
                } else {
                    return D3DERR_UNSUPPORTEDALPHAOPERATION;
                }
            } else {
                out->rgb_src = cp.src;
                out->rgb_mod1 = cp.mod1;
                out->rgb_mod2 = cp.mod2;
                if (!needs_alpha || (ap.uses_tex != 0u && ap.src == G9D3D_CSRC_WHITE)) {
                    out->alpha_src = G9D3D_ASRC_OPAQUE;
                } else if (ap.uses_tex != 0u || dev->tex0_has_alpha == 0u) {
                    out->alpha_src = map_alpha_src(ap.src);
                    out->alpha_mod1 = ap.mod1;
                    out->alpha_mod2 = ap.mod2;
                } else {
                    return D3DERR_UNSUPPORTEDALPHAOPERATION;
                }
            }

            if (dev->tss_address_u == (DWORD)D3DTADDRESS_WRAP) {
                flags |= G9_REPEAT_U;
            }
            if (dev->tss_address_v == (DWORD)D3DTADDRESS_WRAP) {
                flags |= G9_REPEAT_V;
            }
        }
    }

    out->g9_flags = flags;
    out->z_never = z_never;
    return D3D_OK;
}

static int sync_gpu_mip_level(G9D3DDevice7 *dev, DWORD level) {
    if (dev->tex0 == NULL || level >= dev->tex0_levels) {
        return 0;
    }
    if (dev->tex0_gpu_level == level) {
        return 1;
    }
    if (!g9_texture((unsigned)dev->tex0_mip_w[level],
                    (unsigned)dev->tex0_mip_h[level],
                    &g_tex_banks[dev->tex0_bank][dev->tex0_mip_off[level]])) {
        return 0;
    }
    dev->tex0_gpu_level = level;
    return 1;
}

static HRESULT emit_raw_triangle_unculled(
    G9D3DDevice7 *dev,
    const G9D3DDrawState *state,
    const G9D3DTlVert *a,
    const G9D3DTlVert *b,
    const G9D3DTlVert *c,
    D3DCOLOR provoking_color,
    float provoking_fog)
{
    unsigned c0, c1, c2;

    if (dev->shade_mode == D3DSHADE_FLAT) {
        unsigned flat = format_vertex_argb(dev, state, provoking_color);
        c0 = flat;
        c1 = flat;
        c2 = flat;
    } else {
        c0 = format_vertex_argb(dev, state, a->color);
        c1 = format_vertex_argb(dev, state, b->color);
        c2 = format_vertex_argb(dev, state, c->color);
    }

    /* Preserve exact legacy g9_triangle path whenever state is default. */
    if (state->g9_flags == 0u && !dev->fog_enable) {
        G9Vertex tri[3];
        tri[0].x = a->sx; tri[0].y = a->sy; tri[0].z = a->sz; tri[0].argb = c0;
        tri[1].x = b->sx; tri[1].y = b->sy; tri[1].z = b->sz; tri[1].argb = c1;
        tri[2].x = c->sx; tri[2].y = c->sy; tri[2].z = c->sz; tri[2].argb = c2;
        if (!g9_triangle(tri)) {
            return DDERR_GENERIC;
        }
        return D3D_OK;
    }

    {
        G9VertexEx tri[3];
        int use_uv = ((state->g9_flags & G9_TEX) != 0u);
        int mag_lin = (dev->tss_magfilter == (DWORD)D3DTFG_LINEAR);
        int min_lin = (dev->tss_minfilter == (DWORD)D3DTFN_LINEAR);
        float z0 = a->sz, z1 = b->sz, z2 = c->sz;

        if (dev->z_bias != 0u && (state->g9_flags & (G9_ZTEST | G9_ZWRITE)) != 0u) {
            float delta = (float)dev->z_bias / 65535.0f;
            z0 = g9d3d_clampf(z0 - delta, 0.0f, 1.0f);
            z1 = g9d3d_clampf(z1 - delta, 0.0f, 1.0f);
            z2 = g9d3d_clampf(z2 - delta, 0.0f, 1.0f);
        }

        tri[0].x = a->sx; tri[0].y = a->sy; tri[0].z = z0; tri[0].argb = c0;
        tri[0].u = use_uv ? g9d3d_clampf(a->tu, -G9D3D_UV_LIMIT, G9D3D_UV_LIMIT) : 0.0f;
        tri[0].v = use_uv ? g9d3d_clampf(a->tv, -G9D3D_UV_LIMIT, G9D3D_UV_LIMIT) : 0.0f;
        tri[1].x = b->sx; tri[1].y = b->sy; tri[1].z = z1; tri[1].argb = c1;
        tri[1].u = use_uv ? g9d3d_clampf(b->tu, -G9D3D_UV_LIMIT, G9D3D_UV_LIMIT) : 0.0f;
        tri[1].v = use_uv ? g9d3d_clampf(b->tv, -G9D3D_UV_LIMIT, G9D3D_UV_LIMIT) : 0.0f;
        tri[2].x = c->sx; tri[2].y = c->sy; tri[2].z = z2; tri[2].argb = c2;
        tri[2].u = use_uv ? g9d3d_clampf(c->tu, -G9D3D_UV_LIMIT, G9D3D_UV_LIMIT) : 0.0f;
        tri[2].v = use_uv ? g9d3d_clampf(c->tv, -G9D3D_UV_LIMIT, G9D3D_UV_LIMIT) : 0.0f;

        if (use_uv) {
            DWORD level = 0u;
            if (dev->tss_mipfilter == (DWORD)D3DTFP_POINT && dev->tex0_levels > 1u) {
                double rho2 = g9_footprint2(tri, (unsigned)dev->tex0_w, (unsigned)dev->tex0_h);
                double rho2_biased = rho2;
                if (dev->tss_mip_lod_bias != 0.0f) {
                    double clamped = (double)g9d3d_clampf(dev->tss_mip_lod_bias, -16.0f, 16.0f);
                    double scale = (double)g9l_expf(2.0 * clamped * 0.69314718055994530942);
                    rho2_biased = rho2 * scale;
                }
                {
                    double rem = rho2_biased;
                    while (rem > 2.0 && level + 1u < dev->tex0_levels) {
                        ++level;
                        rem *= 0.25;
                    }
                }
                if (level < dev->tss_max_mip_level) {
                    level = dev->tss_max_mip_level;
                }
                if (level >= dev->tex0_levels) {
                    level = dev->tex0_levels - 1u;
                }
                if (mag_lin != min_lin) {
                    int lin = (rho2_biased > 1.0) ? min_lin : mag_lin;
                    mag_lin = lin;
                    min_lin = lin;
                }
            }
            if (!sync_gpu_mip_level(dev, level)) {
                return DDERR_GENERIC;
            }
        }

        {
            const float rhw[3] = { a->rhw, b->rhw, c->rhw };
            float fog_v[3];
            if (dev->shade_mode == D3DSHADE_FLAT) {
                fog_v[0] = provoking_fog;
                fog_v[1] = provoking_fog;
                fog_v[2] = provoking_fog;
            } else {
                fog_v[0] = a->fog;
                fog_v[1] = b->fog;
                fog_v[2] = c->fog;
            }
            if (!g9_sampled(tri, state->g9_flags, dev->perspective ? rhw : NULL,
                            (unsigned)dev->tex0_w, (unsigned)dev->tex0_h,
                            mag_lin, min_lin,
                            dev->fog_enable ? fog_v : NULL, dev->fog_color)) {
                return DDERR_GENERIC;
            }
        }
    }
    return D3D_OK;
}

static HRESULT emit_screen_polygon(
    G9D3DDevice7 *dev,
    const G9D3DDrawState *state,
    const G9D3DScreenVert *poly,
    DWORD count,
    D3DCOLOR provoking_color,
    float provoking_fog,
    int clamp_vp)
{
    double area2;
    float vx0 = (float)dev->viewport.dwX;
    float vy0 = (float)dev->viewport.dwY;
    float vx1 = (float)(dev->viewport.dwX + dev->viewport.dwWidth);
    float vy1 = (float)(dev->viewport.dwY + dev->viewport.dwHeight);
    DWORD i;

    if (count < 3u) {
        return D3D_OK;
    }

    /* Screen-space coordinates have +X right and +Y down:
     * area2 > 0 is clockwise (D3D default front face);
     * area2 < 0 is counter-clockwise (culled by default D3DCULL_CCW). */
    area2 = g9d3d_poly_signed_area2(poly, count);
    if (!g9d3d_float_is_finite((float)area2) || area2 == 0.0) {
        return D3D_OK;
    }
    if (dev->cull_mode == D3DCULL_CCW && area2 < 0.0) {
        return D3D_OK;
    }
    if (dev->cull_mode == D3DCULL_CW && area2 > 0.0) {
        return D3D_OK;
    }

    for (i = 1u; i + 1u < count; ++i) {
        const G9D3DScreenVert *sv0 = &poly[0];
        const G9D3DScreenVert *sv1 = &poly[i];
        const G9D3DScreenVert *sv2 = &poly[i + 1u];
        G9D3DTlVert t0, t1, t2;
        double cross;
        HRESULT hr;

        t0.sx = clamp_vp ? g9d3d_clampf(sv0->sx, vx0, vx1) : sv0->sx;
        t0.sy = clamp_vp ? g9d3d_clampf(sv0->sy, vy0, vy1) : sv0->sy;
        t0.sz = g9d3d_clampf(sv0->sz, 0.0f, 1.0f);
        t0.rhw = sv0->rhw;
        t0.fog = g9d3d_clampf(sv0->fog, 0.0f, 1.0f);
        t0.color = g9d3d_pack_argb_f(sv0->a, sv0->r, sv0->g, sv0->b);
        t0.tu = sv0->tu;
        t0.tv = sv0->tv;

        t1.sx = clamp_vp ? g9d3d_clampf(sv1->sx, vx0, vx1) : sv1->sx;
        t1.sy = clamp_vp ? g9d3d_clampf(sv1->sy, vy0, vy1) : sv1->sy;
        t1.sz = g9d3d_clampf(sv1->sz, 0.0f, 1.0f);
        t1.rhw = sv1->rhw;
        t1.fog = g9d3d_clampf(sv1->fog, 0.0f, 1.0f);
        t1.color = g9d3d_pack_argb_f(sv1->a, sv1->r, sv1->g, sv1->b);
        t1.tu = sv1->tu;
        t1.tv = sv1->tv;

        t2.sx = clamp_vp ? g9d3d_clampf(sv2->sx, vx0, vx1) : sv2->sx;
        t2.sy = clamp_vp ? g9d3d_clampf(sv2->sy, vy0, vy1) : sv2->sy;
        t2.sz = g9d3d_clampf(sv2->sz, 0.0f, 1.0f);
        t2.rhw = sv2->rhw;
        t2.fog = g9d3d_clampf(sv2->fog, 0.0f, 1.0f);
        t2.color = g9d3d_pack_argb_f(sv2->a, sv2->r, sv2->g, sv2->b);
        t2.tu = sv2->tu;
        t2.tv = sv2->tv;

        cross = ((double)t1.sx - (double)t0.sx) * ((double)t2.sy - (double)t0.sy) -
                ((double)t1.sy - (double)t0.sy) * ((double)t2.sx - (double)t0.sx);
        if (cross == 0.0 ||
            (area2 > 0.0 && cross < 0.0) ||
            (area2 < 0.0 && cross > 0.0)) {
            continue;
        }
        hr = emit_raw_triangle_unculled(dev, state, &t0, &t1, &t2,
                                        provoking_color, provoking_fog);
        if (FAILED(hr)) {
            return hr;
        }
    }
    return D3D_OK;
}

static void tl_to_screen_vert(const G9D3DTlVert *v, G9D3DScreenVert *out) {
    out->sx = v->sx;
    out->sy = v->sy;
    out->sz = v->sz;
    out->fog = v->fog;
    out->rhw = v->rhw;
    g9d3d_unpack_argb_f(v->color, &out->a, &out->r, &out->g, &out->b);
    out->tu = v->tu;
    out->tv = v->tv;
}

static HRESULT submit_tl_triangle(
    G9D3DDevice7 *dev,
    const G9D3DDrawState *state,
    const G9D3DTlVert *a,
    const G9D3DTlVert *b,
    const G9D3DTlVert *c,
    D3DCOLOR provoking_color,
    float provoking_fog)
{
    double cross = ((double)b->sx - (double)a->sx) * ((double)c->sy - (double)a->sy) -
                   ((double)b->sy - (double)a->sy) * ((double)c->sx - (double)a->sx);

    if (!g9d3d_float_is_finite((float)cross) || cross == 0.0) {
        return D3D_OK;
    }
    if (dev->cull_mode == D3DCULL_CCW && cross < 0.0) {
        return D3D_OK;
    }
    if (dev->cull_mode == D3DCULL_CW && cross > 0.0) {
        return D3D_OK;
    }

    /* Full-target viewport preserves the exact 1-draw TL path (no polygon splitting);
     * the G9XGPU rasterizer already clips pixels to [0, width) x [0, height). */
    if (is_full_viewport(dev)) {
        return emit_raw_triangle_unculled(dev, state, a, b, c,
                                          provoking_color, provoking_fog);
    }

    {
        float vx0 = (float)dev->viewport.dwX;
        float vy0 = (float)dev->viewport.dwY;
        float vx1 = (float)(dev->viewport.dwX + dev->viewport.dwWidth);
        float vy1 = (float)(dev->viewport.dwY + dev->viewport.dwHeight);
        const G9D3DScreenVert *poly = NULL;
        DWORD count;

        if (a->sx >= vx0 && a->sx <= vx1 && a->sy >= vy0 && a->sy <= vy1 &&
            b->sx >= vx0 && b->sx <= vx1 && b->sy >= vy0 && b->sy <= vy1 &&
            c->sx >= vx0 && c->sx <= vx1 && c->sy >= vy0 && c->sy <= vy1) {
            return emit_raw_triangle_unculled(dev, state, a, b, c,
                                              provoking_color, provoking_fog);
        }

        tl_to_screen_vert(a, &g_scr_a[0]);
        tl_to_screen_vert(b, &g_scr_a[1]);
        tl_to_screen_vert(c, &g_scr_a[2]);
        count = g9d3d_clip_polygon_2d(g_scr_a, g_scr_b, 3u,
                                      (double)vx0, (double)vy0,
                                      (double)vx1, (double)vy1, &poly);
        if (count < 3u) {
            return D3D_OK;
        }
        return emit_screen_polygon(dev, state, poly, count,
                                   provoking_color, provoking_fog, 1);
    }
}

static float eval_vertex_fog(const G9D3DDevice7 *dev, const G9D3DXyzVert *v) {
    float eye[4];
    double ex, ey, ez, d;

    g9d3d_mat_transform_xyz(&dev->mat_wv, v->x, v->y, v->z, eye);
    if (eye[3] != 1.0f && eye[3] != 0.0f) {
        double invw = 1.0 / (double)eye[3];
        ex = (double)eye[0] * invw;
        ey = (double)eye[1] * invw;
        ez = (double)eye[2] * invw;
    } else {
        ex = (double)eye[0];
        ey = (double)eye[1];
        ez = (double)eye[2];
    }

    if (dev->range_fog != 0u) {
        d = g9d3d_sqrt(ex * ex + ey * ey + ez * ez);
    } else {
        d = (ez < 0.0) ? -ez : ez;
    }

    if (dev->fog_mode == (DWORD)D3DFOG_LINEAR) {
        double start = (double)dev->fog_start;
        double end = (double)dev->fog_end;
        if (end == start) {
            return (d < end) ? 1.0f : 0.0f;
        }
        return g9d3d_clampf((float)((end - d) / (end - start)), 0.0f, 1.0f);
    }
    if (dev->fog_mode == (DWORD)D3DFOG_EXP) {
        double arg = (double)dev->fog_density * d;
        return g9d3d_clampf(g9l_expf(-arg), 0.0f, 1.0f);
    }
    if (dev->fog_mode == (DWORD)D3DFOG_EXP2) {
        double u = (double)dev->fog_density * d;
        if (u >= 10.0) {
            return 0.0f;
        }
        return g9d3d_clampf(g9l_expf(-(u * u)), 0.0f, 1.0f);
    }
    return v->fog;
}

static void xyz_to_clip_vert(
    const G9D3DDevice7 *dev,
    const G9D3DXyzVert *v,
    G9D3DClipVert *out)
{
    float clip[4];
    float world[4];
    g9d3d_mat_transform_xyz(&dev->mat_wvp, v->x, v->y, v->z, clip);
    out->x = clip[0];
    out->y = clip[1];
    out->z = clip[2];
    out->w = clip[3];
    if (dev->clip_plane_enable != 0u) {
        g9d3d_mat_transform_xyz(&dev->mat_world, v->x, v->y, v->z, world);
        out->wx = world[0];
        out->wy = world[1];
        out->wz = world[2];
    } else {
        out->wx = 0.0f;
        out->wy = 0.0f;
        out->wz = 0.0f;
    }
    out->fog = (dev->fog_enable != 0u && dev->fog_mode != (DWORD)D3DFOG_NONE)
        ? eval_vertex_fog(dev, v) : v->fog;
    g9d3d_unpack_argb_f(v->color, &out->a, &out->r, &out->g, &out->b);
    out->tu = v->tu;
    out->tv = v->tv;
}

static HRESULT submit_xyz_triangle(
    G9D3DDevice7 *dev,
    const G9D3DDrawState *state,
    const G9D3DXyzVert *v0,
    const G9D3DXyzVert *v1,
    const G9D3DXyzVert *v2,
    D3DCOLOR provoking_color,
    int provoking_idx,
    DWORD draw_flags)
{
    G9D3DClipVert c0, c1, c2;
    DWORD o0, o1, o2;
    int do_clip;
    int all_inside;
    const G9D3DClipVert *clipped = NULL;
    DWORD count;
    float provoking_fog;

    xyz_to_clip_vert(dev, v0, &c0);
    xyz_to_clip_vert(dev, v1, &c1);
    xyz_to_clip_vert(dev, v2, &c2);
    provoking_fog = (provoking_idx == 1) ? c1.fog : c0.fog;

    o0 = g9d3d_clip_outcode(&c0);
    o1 = g9d3d_clip_outcode(&c1);
    o2 = g9d3d_clip_outcode(&c2);
    if ((o0 & o1 & o2) != 0u) {
        return D3D_OK;
    }

    do_clip = (dev->clipping != 0u && (draw_flags & D3DDP_DONOTCLIP) == 0u) ? 1 : 0;
    all_inside = (dev->clip_plane_enable == 0u &&
                  (o0 | o1 | o2) == 0u &&
                  c0.w > G9D3D_W_MIN &&
                  c1.w > G9D3D_W_MIN &&
                  c2.w > G9D3D_W_MIN) ? 1 : 0;

    if (all_inside) {
        g9d3d_copy_clip_vert(&g_clip_a[0], &c0);
        g9d3d_copy_clip_vert(&g_clip_a[1], &c1);
        g9d3d_copy_clip_vert(&g_clip_a[2], &c2);
        if (!g9d3d_project_to_viewport(g_clip_a, 3u, &dev->viewport, 1, g_scr_a)) {
            return D3D_OK;
        }
        return emit_screen_polygon(dev, state, g_scr_a, 3u,
                                   provoking_color, provoking_fog, 1);
    }

    /* When clipping is disabled by the caller, fast-path triangles whose Z and W
     * are valid and whose screen coordinates stay inside the viewport/guardband;
     * otherwise clip safely so G9XGPU never receives invalid Z or out-of-range Q4. */
    if (!do_clip && dev->clip_plane_enable == 0u &&
        c0.w > G9D3D_W_MIN && c1.w > G9D3D_W_MIN && c2.w > G9D3D_W_MIN &&
        ((o0 | o1 | o2) & 3u) == 0u) {
        g9d3d_copy_clip_vert(&g_clip_a[0], &c0);
        g9d3d_copy_clip_vert(&g_clip_a[1], &c1);
        g9d3d_copy_clip_vert(&g_clip_a[2], &c2);
        if (g9d3d_project_to_viewport(g_clip_a, 3u, &dev->viewport, 0, g_scr_a)) {
            int in_guard = 1;
            DWORD k;
            for (k = 0u; k < 3u; ++k) {
                if (g_scr_a[k].sx < -G9D3D_COORD_LIMIT || g_scr_a[k].sx > G9D3D_COORD_LIMIT ||
                    g_scr_a[k].sy < -G9D3D_COORD_LIMIT || g_scr_a[k].sy > G9D3D_COORD_LIMIT ||
                    g_scr_a[k].sz < 0.0f || g_scr_a[k].sz > 1.0f) {
                    in_guard = 0;
                    break;
                }
            }
            if (in_guard && is_full_viewport(dev)) {
                return emit_screen_polygon(dev, state, g_scr_a, 3u,
                                           provoking_color, provoking_fog, 0);
            }
        }
    }

    g9d3d_copy_clip_vert(&g_clip_a[0], &c0);
    g9d3d_copy_clip_vert(&g_clip_a[1], &c1);
    g9d3d_copy_clip_vert(&g_clip_a[2], &c2);
    count = g9d3d_clip_polygon_frustum(g_clip_a, g_clip_b, 3u,
                                       dev->clip_plane_enable, dev->clip_planes, &clipped);
    if (count < 3u) {
        return D3D_OK;
    }
    if (!g9d3d_project_to_viewport(clipped, count, &dev->viewport, 1, g_scr_a)) {
        return D3D_OK;
    }
    return emit_screen_polygon(dev, state, g_scr_a, count,
                               provoking_color, provoking_fog, 1);
}

static HRESULT draw_triangles(
    G9D3DDevice7 *dev,
    D3DPRIMITIVETYPE primitive_type,
    DWORD fvf,
    const G9D3DVertexSource *src,
    DWORD vertex_count,
    const WORD *indices,
    DWORD elem_count,
    DWORD flags)
{
    const DWORD allowed_flags = (DWORD)(
        D3DDP_WAIT | D3DDP_OUTOFORDER | D3DDP_DONOTCLIP |
        D3DDP_DONOTUPDATEEXTENTS | D3DDP_DONOTLIGHT);
    G9D3DFvfLayout layout;
    G9D3DDrawState state;
    G9D3DLighting prepared;
    const G9D3DLighting *lit = NULL;
    G9D3DTexGen tg;
    const G9D3DTexGen *tg_ptr = NULL;
    int is_strided = (src->strided != NULL) ? 1 : 0;
    DWORD prim_count;
    DWORD check_uv;
    DWORD uv_idx;
    HRESULT hr;
    DWORD i;

    if (dev->in_scene == 0u) {
        return D3DERR_SCENE_NOT_IN_SCENE;
    }
    if ((flags & ~allowed_flags) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    switch (primitive_type) {
    case D3DPT_TRIANGLELIST:
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN:
        break;
    case D3DPT_POINTLIST:
    case D3DPT_LINELIST:
    case D3DPT_LINESTRIP:
        return DDERR_UNSUPPORTED;
    default:
        return D3DERR_INVALIDPRIMITIVETYPE;
    }

    if (!g9d3d_decode_fvf(fvf, is_strided, &layout)) {
        return D3DERR_INVALIDVERTEXFORMAT;
    }

    hr = resolve_draw_state(dev, &state);
    if (FAILED(hr)) {
        return hr;
    }

    uv_idx = dev->tss_texcoord_index & 0x0000FFFFu;
    zero_bytes(&tg, (DWORD)sizeof(tg));
    tg.gen = dev->tss_texcoord_index & 0xFFFF0000u;
    tg.idx = uv_idx;
    tg.xform = dev->tss_tex_transform;

    if (is_strided != 0) {
        const D3DDRAWPRIMITIVESTRIDEDDATA *sd = src->strided;
        if (sd == NULL || sd->position.lpvData == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        if (layout.has_normal != 0u && sd->normal.lpvData == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        if (layout.has_diffuse != 0u && sd->diffuse.lpvData == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        if (layout.has_specular != 0u && sd->specular.lpvData == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        if ((state.g9_flags & G9_TEX) != 0u &&
            tg.gen == D3DTSS_TCI_PASSTHRU &&
            uv_idx < layout.tex_count &&
            sd->textureCoords[uv_idx].lpvData == NULL) {
            return DDERR_INVALIDPARAMS;
        }
    } else if (src->interleaved == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    if (vertex_count == 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (vertex_count > G9D3D_MAX_VERTICES) {
        return D3DERR_TOOMANYVERTICES;
    }
    if (elem_count < 3u) {
        return DDERR_INVALIDPARAMS;
    }
    if (elem_count > G9D3D_MAX_INDICES) {
        return D3DERR_TOOMANYPRIMITIVES;
    }
    if (primitive_type == D3DPT_TRIANGLELIST) {
        if ((elem_count % 3u) != 0u) {
            return DDERR_INVALIDPARAMS;
        }
        prim_count = elem_count / 3u;
    } else {
        prim_count = elem_count - 2u;
    }
    if (prim_count > G9D3D_MAX_PRIMS) {
        return D3DERR_TOOMANYPRIMITIVES;
    }

    if (!layout.is_transformed && dev->lighting && !(flags & D3DDP_DONOTLIGHT)) {
        if (!layout.has_normal) return DDERR_UNSUPPORTED;
        if (!prepare_lighting(&prepared, dev)) return DDERR_INVALIDPARAMS;
        lit = &prepared;
    }

    if (layout.is_transformed == 0u && !ensure_wvp(dev)) {
        return D3DERR_INVALIDMATRIX;
    }

    if ((state.g9_flags & G9_TEX) != 0u && layout.is_transformed == 0u) {
        if (tg.gen == D3DTSS_TCI_CAMERASPACENORMAL ||
            tg.gen == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR) {
            if (!layout.has_normal) {
                return DDERR_UNSUPPORTED;
            }
            if (!g9d3d_mat_inv_transpose_3x3(tg.cam_normal, &dev->mat_wv)) {
                return D3DERR_INVALIDMATRIX;
            }
            tg.has_cam_normal = 1;
        }
        tg_ptr = &tg;
    }

    check_uv = ((state.g9_flags & G9_TEX) != 0u &&
                (layout.is_transformed != 0u
                    ? (uv_idx < layout.tex_count)
                    : (tg.gen != D3DTSS_TCI_PASSTHRU ||
                       tg.xform != (DWORD)D3DTTFF_DISABLE ||
                       uv_idx < layout.tex_count))) ? 1u : 0u;

    /* Atomic pre-validation pass so bad indices or vertices never partially draw. */
    for (i = 0u; i < elem_count; ++i) {
        DWORD vidx = (indices != NULL) ? (DWORD)indices[i] : i;
        if (vidx >= vertex_count) {
            return DDERR_INVALIDPARAMS;
        }
        if (layout.is_transformed != 0u) {
            G9D3DTlVert v;
            read_tl_vertex(src, vidx, &layout, uv_idx, &v);
            if (!validate_tl_vertex(&v, check_uv)) {
                return DDERR_INVALIDPARAMS;
            }
        } else {
            G9D3DXyzVert v;
            if (!read_xyz_vertex(dev, lit, tg_ptr, src, vidx, &layout, &v) ||
                !validate_xyz_vertex(dev, &v, check_uv)) {
                return DDERR_INVALIDPARAMS;
            }
        }
    }

    if (state.z_never != 0u) {
        return D3D_OK;
    }

    if (layout.is_transformed != 0u) {
        if (primitive_type == D3DPT_TRIANGLELIST) {
            for (i = 0u; i < elem_count; i += 3u) {
                G9D3DTlVert v0, v1, v2;
                DWORD i0 = (indices != NULL) ? (DWORD)indices[i] : i;
                DWORD i1 = (indices != NULL) ? (DWORD)indices[i + 1u] : (i + 1u);
                DWORD i2 = (indices != NULL) ? (DWORD)indices[i + 2u] : (i + 2u);
                read_tl_vertex(src, i0, &layout, uv_idx, &v0);
                read_tl_vertex(src, i1, &layout, uv_idx, &v1);
                read_tl_vertex(src, i2, &layout, uv_idx, &v2);
                hr = submit_tl_triangle(dev, &state, &v0, &v1, &v2, v0.color, v0.fog);
                if (FAILED(hr)) {
                    return hr;
                }
            }
        } else if (primitive_type == D3DPT_TRIANGLESTRIP) {
            for (i = 0u; i + 2u < elem_count; ++i) {
                G9D3DTlVert v0, v1, v2;
                DWORD i0 = (indices != NULL) ? (DWORD)indices[i] : i;
                DWORD i1 = (indices != NULL) ? (DWORD)indices[i + 1u] : (i + 1u);
                DWORD i2 = (indices != NULL) ? (DWORD)indices[i + 2u] : (i + 2u);
                read_tl_vertex(src, i0, &layout, uv_idx, &v0);
                if ((i & 1u) == 0u) {
                    read_tl_vertex(src, i1, &layout, uv_idx, &v1);
                    read_tl_vertex(src, i2, &layout, uv_idx, &v2);
                } else {
                    /* Odd strip triangles reverse winding; provoking vertex stays v[i]. */
                    read_tl_vertex(src, i2, &layout, uv_idx, &v1);
                    read_tl_vertex(src, i1, &layout, uv_idx, &v2);
                }
                hr = submit_tl_triangle(dev, &state, &v0, &v1, &v2, v0.color, v0.fog);
                if (FAILED(hr)) {
                    return hr;
                }
            }
        } else {
            /* D3DPT_TRIANGLEFAN: hub v[0], wedge (v[0], v[i+1], v[i+2]), provoking v[i+1]. */
            G9D3DTlVert hub;
            DWORD i0 = (indices != NULL) ? (DWORD)indices[0] : 0u;
            read_tl_vertex(src, i0, &layout, uv_idx, &hub);
            for (i = 0u; i + 2u < elem_count; ++i) {
                G9D3DTlVert v1, v2;
                DWORD i1 = (indices != NULL) ? (DWORD)indices[i + 1u] : (i + 1u);
                DWORD i2 = (indices != NULL) ? (DWORD)indices[i + 2u] : (i + 2u);
                read_tl_vertex(src, i1, &layout, uv_idx, &v1);
                read_tl_vertex(src, i2, &layout, uv_idx, &v2);
                hr = submit_tl_triangle(dev, &state, &hub, &v1, &v2, v1.color, v1.fog);
                if (FAILED(hr)) {
                    return hr;
                }
            }
        }
    } else {
        if (primitive_type == D3DPT_TRIANGLELIST) {
            for (i = 0u; i < elem_count; i += 3u) {
                G9D3DXyzVert v0, v1, v2;
                DWORD i0 = (indices != NULL) ? (DWORD)indices[i] : i;
                DWORD i1 = (indices != NULL) ? (DWORD)indices[i + 1u] : (i + 1u);
                DWORD i2 = (indices != NULL) ? (DWORD)indices[i + 2u] : (i + 2u);
                read_xyz_vertex(dev, lit, tg_ptr, src, i0, &layout, &v0);
                read_xyz_vertex(dev, lit, tg_ptr, src, i1, &layout, &v1);
                read_xyz_vertex(dev, lit, tg_ptr, src, i2, &layout, &v2);
                hr = submit_xyz_triangle(dev, &state, &v0, &v1, &v2, v0.color, 0, flags);
                if (FAILED(hr)) {
                    return hr;
                }
            }
        } else if (primitive_type == D3DPT_TRIANGLESTRIP) {
            for (i = 0u; i + 2u < elem_count; ++i) {
                G9D3DXyzVert v0, v1, v2;
                DWORD i0 = (indices != NULL) ? (DWORD)indices[i] : i;
                DWORD i1 = (indices != NULL) ? (DWORD)indices[i + 1u] : (i + 1u);
                DWORD i2 = (indices != NULL) ? (DWORD)indices[i + 2u] : (i + 2u);
                read_xyz_vertex(dev, lit, tg_ptr, src, i0, &layout, &v0);
                if ((i & 1u) == 0u) {
                    read_xyz_vertex(dev, lit, tg_ptr, src, i1, &layout, &v1);
                    read_xyz_vertex(dev, lit, tg_ptr, src, i2, &layout, &v2);
                } else {
                    read_xyz_vertex(dev, lit, tg_ptr, src, i2, &layout, &v1);
                    read_xyz_vertex(dev, lit, tg_ptr, src, i1, &layout, &v2);
                }
                hr = submit_xyz_triangle(dev, &state, &v0, &v1, &v2, v0.color, 0, flags);
                if (FAILED(hr)) {
                    return hr;
                }
            }
        } else {
            G9D3DXyzVert hub;
            DWORD i0 = (indices != NULL) ? (DWORD)indices[0] : 0u;
            read_xyz_vertex(dev, lit, tg_ptr, src, i0, &layout, &hub);
            for (i = 0u; i + 2u < elem_count; ++i) {
                G9D3DXyzVert v1, v2;
                DWORD i1 = (indices != NULL) ? (DWORD)indices[i + 1u] : (i + 1u);
                DWORD i2 = (indices != NULL) ? (DWORD)indices[i + 2u] : (i + 2u);
                read_xyz_vertex(dev, lit, tg_ptr, src, i1, &layout, &v1);
                read_xyz_vertex(dev, lit, tg_ptr, src, i2, &layout, &v2);
                hr = submit_xyz_triangle(dev, &state, &hub, &v1, &v2, v1.color, 1, flags);
                if (FAILED(hr)) {
                    return hr;
                }
            }
        }
    }

    return D3D_OK;
}

static HRESULT clear_subrect(
    DWORD x0,
    DWORD y0,
    DWORD x1,
    DWORD y1,
    DWORD flags,
    D3DCOLOR color,
    float z)
{
    int want_color = ((flags & D3DCLEAR_TARGET) != 0u) ? 1 : 0;
    int want_depth = ((flags & D3DCLEAR_ZBUFFER) != 0u) ? 1 : 0;

    if (x0 >= x1 || y0 >= y1) {
        return D3D_OK;
    }
    if (want_color && !want_depth) {
        if (!g9_blit((unsigned)x0, (unsigned)y0,
                     (unsigned)(x1 - x0), (unsigned)(y1 - y0),
                     opaque_argb(color), NULL, 0u)) {
            return DDERR_GENERIC;
        }
        return D3D_OK;
    }
    {
        G9VertexEx t1[3], t2[3];
        unsigned clear_flags = want_color ? (unsigned)G9_ZWRITE
                                          : (unsigned)(G9_ZWRITE | G9_BLEND);
        unsigned clear_col = want_color ? opaque_argb(color) : 0x00000000u;
        float fx0 = (float)x0;
        float fy0 = (float)y0;
        float fx1 = (float)x1;
        float fy1 = (float)y1;

        t1[0].x = fx0; t1[0].y = fy0; t1[0].z = z; t1[0].argb = clear_col; t1[0].u = 0.0f; t1[0].v = 0.0f;
        t1[1].x = fx1; t1[1].y = fy0; t1[1].z = z; t1[1].argb = clear_col; t1[1].u = 0.0f; t1[1].v = 0.0f;
        t1[2].x = fx1; t1[2].y = fy1; t1[2].z = z; t1[2].argb = clear_col; t1[2].u = 0.0f; t1[2].v = 0.0f;

        t2[0].x = fx0; t2[0].y = fy0; t2[0].z = z; t2[0].argb = clear_col; t2[0].u = 0.0f; t2[0].v = 0.0f;
        t2[1].x = fx1; t2[1].y = fy1; t2[1].z = z; t2[1].argb = clear_col; t2[1].u = 0.0f; t2[1].v = 0.0f;
        t2[2].x = fx0; t2[2].y = fy1; t2[2].z = z; t2[2].argb = clear_col; t2[2].u = 0.0f; t2[2].v = 0.0f;

        if (!g9_triangle_ex(t1, clear_flags) || !g9_triangle_ex(t2, clear_flags)) {
            return DDERR_GENERIC;
        }
    }
    return D3D_OK;
}

static HRESULT resolve_transform_slot(
    G9D3DDevice7 *dev,
    D3DTRANSFORMSTATETYPE state,
    D3DMATRIX **out_slot)
{
    *out_slot = NULL;
    switch (state) {
    case D3DTRANSFORMSTATE_WORLD:
        *out_slot = &dev->mat_world;
        return D3D_OK;
    case D3DTRANSFORMSTATE_VIEW:
        *out_slot = &dev->mat_view;
        return D3D_OK;
    case D3DTRANSFORMSTATE_PROJECTION:
        *out_slot = &dev->mat_proj;
        return D3D_OK;
    case D3DTRANSFORMSTATE_TEXTURE0:
        *out_slot = &dev->mat_tex0;
        return D3D_OK;
    case D3DTRANSFORMSTATE_WORLD1:
    case D3DTRANSFORMSTATE_WORLD2:
    case D3DTRANSFORMSTATE_WORLD3:
    case D3DTRANSFORMSTATE_TEXTURE1:
    case D3DTRANSFORMSTATE_TEXTURE2:
    case D3DTRANSFORMSTATE_TEXTURE3:
    case D3DTRANSFORMSTATE_TEXTURE4:
    case D3DTRANSFORMSTATE_TEXTURE5:
    case D3DTRANSFORMSTATE_TEXTURE6:
    case D3DTRANSFORMSTATE_TEXTURE7:
        return DDERR_UNSUPPORTED;
    default:
        return DDERR_INVALIDPARAMS;
    }
}

static HRESULT apply_transform(G9D3DDevice7 *dev, D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m) {
    D3DMATRIX *slot = NULL;
    HRESULT hr = resolve_transform_slot(dev, state, &slot);
    if (FAILED(hr)) return hr;
    g9d3d_mat_copy(slot, m);
    if (state != D3DTRANSFORMSTATE_TEXTURE0) {
        dev->wvp_dirty = 1u;
    }
    return D3D_OK;
}

static HRESULT apply_viewport(G9D3DDevice7 *dev, const D3DVIEWPORT7 *data) {
    dev->viewport.dwX = data->dwX;
    dev->viewport.dwY = data->dwY;
    dev->viewport.dwWidth = data->dwWidth;
    dev->viewport.dwHeight = data->dwHeight;
    dev->viewport.dvMinZ = data->dvMinZ;
    dev->viewport.dvMaxZ = data->dvMaxZ;
    return D3D_OK;
}

/* =========================================================================
 * IUnknown methods (slots 0..2)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE dev_QueryInterface(
    IDirect3DDevice7 *This,
    REFIID riid,
    void **ppvObject)
{
    G9D3DDevice7 *dev;

    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;

    dev = device_from_iface(This);
    if (dev == NULL || riid == NULL) {
        return E_INVALIDARG;
    }

    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirect3ddevice7)) {
        atomic_add_u32(&dev->refcount, 1);
        *ppvObject = This;
        return S_OK;
    }

    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dev_AddRef(IDirect3DDevice7 *This) {
    G9D3DDevice7 *dev = device_from_iface(This);
    if (dev == NULL) {
        return 0u;
    }
    return atomic_add_u32(&dev->refcount, 1);
}

static ULONG STDMETHODCALLTYPE dev_Release(IDirect3DDevice7 *This) {
    G9D3DDevice7 *dev = device_from_iface(This);
    ULONG remaining;

    if (dev == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&dev->refcount, -1);
    if (remaining == 0u) {
        IDirectDrawSurface7 *tex = dev->tex0;
        dev->tex0 = NULL;
        dev->tex0_w = 0u;
        dev->tex0_h = 0u;
        dev->tex0_has_alpha = 0u;
        dev->tex0_levels = 0u;
        dev->tex0_gpu_level = 0u;
        dev->in_scene = 0u;
        dev->recording_sb = 0u;
        dev->active = 0u;
        dev->width = 0u;
        dev->height = 0u;
        sb_release_all(1);
        if (tex != NULL) {
            IDirectDrawSurface7_Release(tex);
        }
        g9_end();
    }
    return remaining;
}

/* =========================================================================
 * Implemented IDirect3DDevice7 methods
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE dev_GetCaps(IDirect3DDevice7 *This, D3DDEVICEDESC7 *desc) {
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL || desc == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    zero_bytes(desc, (DWORD)sizeof(*desc));
    desc->dwDevCaps =
        D3DDEVCAPS_FLOATTLVERTEX |
        D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
        D3DDEVCAPS_TEXTURESYSTEMMEMORY |
        D3DDEVCAPS_DRAWPRIMTLVERTEX |
        D3DDEVCAPS_DRAWPRIMITIVES2 |
        D3DDEVCAPS_HWRASTERIZATION;
    desc->dpcLineCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
    desc->dpcTriCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
    desc->dpcTriCaps.dwMiscCaps =
        D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
        D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_MASKZ;
    desc->dpcTriCaps.dwRasterCaps =
        D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL |
        D3DPRASTERCAPS_ZBIAS | D3DPRASTERCAPS_FOGVERTEX |
        D3DPRASTERCAPS_FOGRANGE | D3DPRASTERCAPS_MIPMAPLODBIAS;
    desc->dpcTriCaps.dwAlphaCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS |
        D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL | D3DPCMPCAPS_GREATER |
        D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    desc->dpcTriCaps.dwZCmpCaps = desc->dpcTriCaps.dwAlphaCmpCaps;
    desc->dpcTriCaps.dwSrcBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCALPHA |
        D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_BOTHSRCALPHA;
    desc->dpcTriCaps.dwDestBlendCaps =
        D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR |
        D3DPBLENDCAPS_INVSRCCOLOR | D3DPBLENDCAPS_INVSRCALPHA;
    desc->dpcTriCaps.dwShadeCaps =
        D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB |
        D3DPSHADECAPS_ALPHAFLATBLEND | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
        D3DPSHADECAPS_FOGFLAT | D3DPSHADECAPS_FOGGOURAUD;
    desc->dpcTriCaps.dwTextureCaps =
        D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA |
        D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE;
    desc->dpcTriCaps.dwTextureFilterCaps =
        D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFLINEAR |
        D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MAGFPOINT |
        D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPNEAREST | D3DPTFILTERCAPS_MIPLINEAR;
    desc->dpcTriCaps.dwTextureBlendCaps =
        D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE |
        D3DPTBLENDCAPS_MODULATEALPHA | D3DPTBLENDCAPS_COPY;
    desc->dpcTriCaps.dwTextureAddressCaps =
        D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_INDEPENDENTUV;
    desc->dwDeviceRenderBitDepth = DDBD_32;
    desc->dwDeviceZBufferBitDepth = DDBD_16;
    desc->dwMinTextureWidth = 1u;
    desc->dwMinTextureHeight = 1u;
    desc->dwMaxTextureWidth = G9D3D_MAX_TEX_DIM;
    desc->dwMaxTextureHeight = G9D3D_MAX_TEX_DIM;
    desc->dwMaxTextureRepeat = 32u;
    desc->dwMaxAnisotropy = 1u;
    desc->dwFVFCaps = G9D3D_MAX_STAGES;
    desc->dwTextureOpCaps =
        D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 |
        D3DTEXOPCAPS_SELECTARG2 | D3DTEXOPCAPS_MODULATE;
    desc->wMaxTextureBlendStages = 1u;
    desc->wMaxSimultaneousTextures = 1u;
    desc->dwMaxActiveLights = G9D3D_LIGHTS;
    desc->dvMaxVertexW = 0.0f;
    desc->wMaxUserClipPlanes = G9D3D_MAX_CLIPPLANES;
    desc->wMaxVertexBlendMatrices = 0u;
    desc->dwVertexProcessingCaps = 0u;
    copy_bytes(&desc->deviceGUID, &g_clsid_g9d3d7, (DWORD)sizeof(GUID));
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_EnumTextureFormats(
    IDirect3DDevice7 *This,
    LPD3DENUMPIXELFORMATSCALLBACK cb,
    void *ctx)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    DDPIXELFORMAT pf;

    if (dev == NULL || cb == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    /* 1. 32-bit A8R8G8B8 */
    zero_bytes(&pf, (DWORD)sizeof(pf));
    pf.dwSize = (DWORD)sizeof(pf);
    pf.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
    pf.dwRGBBitCount = 32u;
    pf.dwRBitMask = 0x00FF0000u;
    pf.dwGBitMask = 0x0000FF00u;
    pf.dwBBitMask = 0x000000FFu;
    pf.dwRGBAlphaBitMask = 0xFF000000u;
    if (cb(&pf, ctx) == (HRESULT)D3DENUMRET_CANCEL) {
        return D3D_OK;
    }

    /* 2. 32-bit X8R8G8B8 */
    zero_bytes(&pf, (DWORD)sizeof(pf));
    pf.dwSize = (DWORD)sizeof(pf);
    pf.dwFlags = DDPF_RGB;
    pf.dwRGBBitCount = 32u;
    pf.dwRBitMask = 0x00FF0000u;
    pf.dwGBitMask = 0x0000FF00u;
    pf.dwBBitMask = 0x000000FFu;
    pf.dwRGBAlphaBitMask = 0u;
    if (cb(&pf, ctx) == (HRESULT)D3DENUMRET_CANCEL) return D3D_OK;

    /* 3. 16-bit R5G6B5 */
    zero_bytes(&pf, (DWORD)sizeof(pf));
    pf.dwSize = (DWORD)sizeof(pf);
    pf.dwFlags = DDPF_RGB;
    pf.dwRGBBitCount = 16u;
    pf.dwRBitMask = 0xf800u;
    pf.dwGBitMask = 0x07e0u;
    pf.dwBBitMask = 31u;
    (void)cb(&pf, ctx);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_BeginScene(IDirect3DDevice7 *This) {
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (dev->in_scene != 0u) {
        return D3DERR_SCENE_IN_SCENE;
    }
    dev->in_scene = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_EndScene(IDirect3DDevice7 *This) {
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (dev->in_scene == 0u) {
        return D3DERR_SCENE_NOT_IN_SCENE;
    }
    dev->in_scene = 0u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_Clear(
    IDirect3DDevice7 *This,
    DWORD count,
    D3DRECT *rects,
    DWORD flags,
    D3DCOLOR color,
    D3DVALUE z,
    DWORD stencil)
{
    const DWORD all_clear = (DWORD)(D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    G9D3DDevice7 *dev = device_from_iface(This);
    LONG vp_x0, vp_y0, vp_x1, vp_y1;
    DWORD i;

    (void)stencil;

    if (dev == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (flags == 0u || (flags & ~all_clear) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((flags & D3DCLEAR_STENCIL) != 0u) {
        return D3DERR_STENCILBUFFER_NOTPRESENT;
    }
    if ((flags & D3DCLEAR_ZBUFFER) != 0u) {
        if (!g9d3d_float_is_finite(z) || z < 0.0f || z > 1.0f) {
            return DDERR_INVALIDPARAMS;
        }
    }
    if ((count == 0u && rects != NULL) || (count > 0u && rects == NULL)) {
        return DDERR_INVALIDPARAMS;
    }

    vp_x0 = (LONG)dev->viewport.dwX;
    vp_y0 = (LONG)dev->viewport.dwY;
    vp_x1 = (LONG)(dev->viewport.dwX + dev->viewport.dwWidth);
    vp_y1 = (LONG)(dev->viewport.dwY + dev->viewport.dwHeight);

    if (count == 0u) {
        if (is_full_viewport(dev)) {
            if ((flags & D3DCLEAR_TARGET) != 0u) {
                if (!g9_clear(opaque_argb(color))) {
                    return DDERR_GENERIC;
                }
            }
            if ((flags & D3DCLEAR_ZBUFFER) != 0u) {
                if (!g9_depth_clear((float)z)) {
                    return DDERR_GENERIC;
                }
            }
            return D3D_OK;
        }
        return clear_subrect((DWORD)vp_x0, (DWORD)vp_y0,
                             (DWORD)vp_x1, (DWORD)vp_y1,
                             flags, color, (float)z);
    }

    /* Validate all rectangles atomically before executing any clear. */
    for (i = 0u; i < count; ++i) {
        if (rects[i].x1 >= rects[i].x2 || rects[i].y1 >= rects[i].y2) {
            return DDERR_INVALIDPARAMS;
        }
    }

    for (i = 0u; i < count; ++i) {
        LONG rx0 = rects[i].x1;
        LONG ry0 = rects[i].y1;
        LONG rx1 = rects[i].x2;
        LONG ry1 = rects[i].y2;
        HRESULT hr;

        if (rx0 < vp_x0) rx0 = vp_x0;
        if (ry0 < vp_y0) ry0 = vp_y0;
        if (rx1 > vp_x1) rx1 = vp_x1;
        if (ry1 > vp_y1) ry1 = vp_y1;
        if (rx0 >= rx1 || ry0 >= ry1) {
            continue;
        }

        if (rx0 == 0 && ry0 == 0 &&
            rx1 == (LONG)dev->width && ry1 == (LONG)dev->height) {
            if ((flags & D3DCLEAR_TARGET) != 0u) {
                if (!g9_clear(opaque_argb(color))) {
                    return DDERR_GENERIC;
                }
            }
            if ((flags & D3DCLEAR_ZBUFFER) != 0u) {
                if (!g9_depth_clear((float)z)) {
                    return DDERR_GENERIC;
                }
            }
        } else {
            hr = clear_subrect((DWORD)rx0, (DWORD)ry0,
                               (DWORD)rx1, (DWORD)ry1,
                               flags, color, (float)z);
            if (FAILED(hr)) {
                return hr;
            }
        }
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetTransform(
    IDirect3DDevice7 *This,
    D3DTRANSFORMSTATETYPE state,
    D3DMATRIX *matrix)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    D3DMATRIX *slot = NULL;
    HRESULT hr;

    if (dev == NULL || matrix == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = resolve_transform_slot(dev, state, &slot);
    if (FAILED(hr)) {
        return hr;
    }
    if (!g9d3d_mat_is_finite(matrix)) {
        return D3DERR_INVALIDMATRIX;
    }
    if (sb_record_transform(dev, state, matrix)) {
        return D3D_OK;
    }
    return apply_transform(dev, state, matrix);
}

static HRESULT STDMETHODCALLTYPE dev_GetTransform(
    IDirect3DDevice7 *This,
    D3DTRANSFORMSTATETYPE state,
    D3DMATRIX *matrix)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    D3DMATRIX *slot = NULL;
    HRESULT hr;

    if (dev == NULL || matrix == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = resolve_transform_slot(dev, state, &slot);
    if (FAILED(hr)) {
        return hr;
    }
    g9d3d_mat_copy(matrix, slot);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_MultiplyTransform(
    IDirect3DDevice7 *This,
    D3DTRANSFORMSTATETYPE state,
    D3DMATRIX *matrix)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    D3DMATRIX *slot = NULL;
    HRESULT hr;

    if (dev == NULL || matrix == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = resolve_transform_slot(dev, state, &slot);
    if (FAILED(hr)) {
        return hr;
    }
    if (!g9d3d_mat_is_finite(matrix)) {
        return D3DERR_INVALIDMATRIX;
    }
    /* Direct3D 7 MultiplyTransform pre-multiplies: New = matrix * Current. */
    if (!g9d3d_mat_mul(slot, matrix, slot)) {
        return D3DERR_INVALIDMATRIX;
    }
    if (state != D3DTRANSFORMSTATE_TEXTURE0) {
        dev->wvp_dirty = 1u;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetViewport(IDirect3DDevice7 *This, D3DVIEWPORT7 *data) {
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL || data == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (!g9d3d_float_is_finite(data->dvMinZ) || !g9d3d_float_is_finite(data->dvMaxZ) ||
        data->dvMinZ < 0.0f || data->dvMaxZ > 1.0f || data->dvMinZ > data->dvMaxZ) {
        return DDERR_INVALIDPARAMS;
    }
    if (data->dwWidth == 0u || data->dwHeight == 0u ||
        data->dwX >= dev->width || data->dwY >= dev->height ||
        data->dwWidth > dev->width - data->dwX ||
        data->dwHeight > dev->height - data->dwY) {
        return DDERR_INVALIDPARAMS;
    }
    if (sb_record_viewport(dev, data)) {
        return D3D_OK;
    }
    return apply_viewport(dev, data);
}

static HRESULT STDMETHODCALLTYPE dev_GetViewport(IDirect3DDevice7 *This, D3DVIEWPORT7 *data) {
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL || data == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    data->dwX = dev->viewport.dwX;
    data->dwY = dev->viewport.dwY;
    data->dwWidth = dev->viewport.dwWidth;
    data->dwHeight = dev->viewport.dwHeight;
    data->dvMinZ = dev->viewport.dvMinZ;
    data->dvMaxZ = dev->viewport.dvMaxZ;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetRenderState(
    IDirect3DDevice7 *This,
    D3DRENDERSTATETYPE state,
    DWORD value)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    int rec;

    if (dev == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    rec = (dev->recording_sb != 0u);

#define RS_STORE(bit, field, val) do { \
    if (rec) { g_sb_rec.field = (val); g_sb_rec.rs_mask |= (bit); } \
    else { dev->field = (val); } \
} while (0)
#define TSS_STORE(bit, field, val) do { \
    if (rec) { g_sb_rec.field = (val); g_sb_rec.tss_mask |= (bit); } \
    else { dev->field = (val); } \
} while (0)

    switch (state) {
    case D3DRENDERSTATE_CULLMODE:
        if (value == D3DCULL_NONE || value == D3DCULL_CW || value == D3DCULL_CCW) {
            RS_STORE(SB_RS_CULLMODE, cull_mode, value);
            return D3D_OK;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_SHADEMODE:
        if (value == D3DSHADE_FLAT || value == D3DSHADE_GOURAUD) {
            RS_STORE(SB_RS_SHADEMODE, shade_mode, value);
            return D3D_OK;
        }
        if (value == D3DSHADE_PHONG) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_FILLMODE:
        if (value == D3DFILL_SOLID) {
            RS_STORE(SB_RS_FILLMODE, fill_mode, value);
            return D3D_OK;
        }
        if (value == D3DFILL_POINT || value == D3DFILL_WIREFRAME) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_ZENABLE:
        if (value == D3DZB_FALSE || value == D3DZB_TRUE) {
            RS_STORE(SB_RS_ZENABLE, z_enable, value);
            return D3D_OK;
        }
        if (value == D3DZB_USEW) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_ZWRITEENABLE:
        RS_STORE(SB_RS_ZWRITEENABLE, z_write_enable, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_ZFUNC:
        if (value < D3DCMP_NEVER || value > D3DCMP_ALWAYS)
            return DDERR_INVALIDPARAMS;
        RS_STORE(SB_RS_ZFUNC, z_func, value);
        return D3D_OK;

    case D3DRENDERSTATE_ZBIAS:
        if (value <= 16u) {
            RS_STORE(SB_RS_ZBIAS, z_bias, value);
            return D3D_OK;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_ALPHATESTENABLE:
        RS_STORE(SB_RS_ALPHATEST, alpha_test, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_ALPHAREF:
        RS_STORE(SB_RS_ALPHAREF, alpha_ref, value & 255u);
        return D3D_OK;

    case D3DRENDERSTATE_ALPHAFUNC:
        if (value < D3DCMP_NEVER || value > D3DCMP_ALWAYS)
            return DDERR_INVALIDPARAMS;
        RS_STORE(SB_RS_ALPHAFUNC, alpha_func, value);
        return D3D_OK;

    case D3DRENDERSTATE_ALPHABLENDENABLE:
        RS_STORE(SB_RS_ALPHABLEND, alpha_blend_enable, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_SRCBLEND:
        if (value == D3DBLEND_ZERO || value == D3DBLEND_ONE ||
            value == D3DBLEND_SRCALPHA || value == D3DBLEND_DESTCOLOR ||
            value == D3DBLEND_BOTHSRCALPHA) {
            RS_STORE(SB_RS_SRCBLEND, src_blend, value);
            return D3D_OK;
        }
        if (value >= (DWORD)D3DBLEND_ZERO && value <= (DWORD)D3DBLEND_BOTHINVSRCALPHA) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_DESTBLEND:
        if (value == D3DBLEND_ZERO || value == D3DBLEND_ONE ||
            value == D3DBLEND_SRCCOLOR || value == D3DBLEND_INVSRCCOLOR ||
            value == D3DBLEND_INVSRCALPHA) {
            RS_STORE(SB_RS_DESTBLEND, dest_blend, value);
            return D3D_OK;
        }
        if (value >= (DWORD)D3DBLEND_ZERO && value <= (DWORD)D3DBLEND_BOTHINVSRCALPHA) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_CLIPPING:
        RS_STORE(SB_RS_CLIPPING, clipping, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_CLIPPLANEENABLE:
        if ((value & ~((1u << G9D3D_MAX_CLIPPLANES) - 1u)) != 0u) {
            return DDERR_UNSUPPORTED;
        }
        RS_STORE(SB_RS_CLIPPLANEENABLE, clip_plane_enable, value);
        return D3D_OK;

    case D3DRENDERSTATE_LIGHTING:
        RS_STORE(SB_RS_LIGHTING, lighting, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_TEXTUREADDRESS: {
        HRESULT hr = validate_tex_address(value);
        if (SUCCEEDED(hr)) {
            TSS_STORE(SB_TSS_ADDRESSU, tss_address_u, value);
            TSS_STORE(SB_TSS_ADDRESSV, tss_address_v, value);
        }
        return hr;
    }

    case D3DRENDERSTATE_TEXTUREADDRESSU: {
        HRESULT hr = validate_tex_address(value);
        if (SUCCEEDED(hr)) {
            TSS_STORE(SB_TSS_ADDRESSU, tss_address_u, value);
        }
        return hr;
    }

    case D3DRENDERSTATE_TEXTUREADDRESSV: {
        HRESULT hr = validate_tex_address(value);
        if (SUCCEEDED(hr)) {
            TSS_STORE(SB_TSS_ADDRESSV, tss_address_v, value);
        }
        return hr;
    }

    case D3DRENDERSTATE_TEXTUREMAG:
        if (value == (DWORD)D3DFILTER_NEAREST) {
            TSS_STORE(SB_TSS_MAGFILTER, tss_magfilter, (DWORD)D3DTFG_POINT);
            return D3D_OK;
        }
        if (value == (DWORD)D3DFILTER_LINEAR) {
            TSS_STORE(SB_TSS_MAGFILTER, tss_magfilter, (DWORD)D3DTFG_LINEAR);
            return D3D_OK;
        }
        if (value >= (DWORD)D3DFILTER_MIPNEAREST && value <= (DWORD)D3DFILTER_LINEARMIPLINEAR) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_TEXTUREMIN:
        if (value == (DWORD)D3DFILTER_NEAREST) {
            TSS_STORE(SB_TSS_MINFILTER, tss_minfilter, (DWORD)D3DTFN_POINT);
            TSS_STORE(SB_TSS_MIPFILTER, tss_mipfilter, (DWORD)D3DTFP_NONE);
            return D3D_OK;
        }
        if (value == (DWORD)D3DFILTER_LINEAR) {
            TSS_STORE(SB_TSS_MINFILTER, tss_minfilter, (DWORD)D3DTFN_LINEAR);
            TSS_STORE(SB_TSS_MIPFILTER, tss_mipfilter, (DWORD)D3DTFP_NONE);
            return D3D_OK;
        }
        if (value == (DWORD)D3DFILTER_MIPNEAREST) {
            TSS_STORE(SB_TSS_MINFILTER, tss_minfilter, (DWORD)D3DTFN_POINT);
            TSS_STORE(SB_TSS_MIPFILTER, tss_mipfilter, (DWORD)D3DTFP_POINT);
            return D3D_OK;
        }
        if (value == (DWORD)D3DFILTER_MIPLINEAR) {
            TSS_STORE(SB_TSS_MINFILTER, tss_minfilter, (DWORD)D3DTFN_LINEAR);
            TSS_STORE(SB_TSS_MIPFILTER, tss_mipfilter, (DWORD)D3DTFP_POINT);
            return D3D_OK;
        }
        if (value == (DWORD)D3DFILTER_LINEARMIPNEAREST ||
            value == (DWORD)D3DFILTER_LINEARMIPLINEAR) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_TEXTUREMAPBLEND:
        if (value == (DWORD)D3DTBLEND_DECAL || value == (DWORD)D3DTBLEND_COPY) {
            TSS_STORE(SB_TSS_COLOROP, tss_colorop, (DWORD)D3DTOP_SELECTARG1);
            TSS_STORE(SB_TSS_COLORARG1, tss_colorarg1, D3DTA_TEXTURE);
            TSS_STORE(SB_TSS_ALPHAOP, tss_alphaop, (DWORD)D3DTOP_SELECTARG1);
            TSS_STORE(SB_TSS_ALPHAARG1, tss_alphaarg1, D3DTA_TEXTURE);
            return D3D_OK;
        }
        if (value == (DWORD)D3DTBLEND_MODULATE) {
            TSS_STORE(SB_TSS_COLOROP, tss_colorop, (DWORD)D3DTOP_MODULATE);
            TSS_STORE(SB_TSS_COLORARG1, tss_colorarg1, D3DTA_TEXTURE);
            TSS_STORE(SB_TSS_COLORARG2, tss_colorarg2, D3DTA_CURRENT);
            TSS_STORE(SB_TSS_ALPHAOP, tss_alphaop, (DWORD)D3DTOP_SELECTARG1);
            TSS_STORE(SB_TSS_ALPHAARG1, tss_alphaarg1, D3DTA_TEXTURE);
            return D3D_OK;
        }
        if (value == (DWORD)D3DTBLEND_MODULATEALPHA) {
            TSS_STORE(SB_TSS_COLOROP, tss_colorop, (DWORD)D3DTOP_MODULATE);
            TSS_STORE(SB_TSS_COLORARG1, tss_colorarg1, D3DTA_TEXTURE);
            TSS_STORE(SB_TSS_COLORARG2, tss_colorarg2, D3DTA_CURRENT);
            TSS_STORE(SB_TSS_ALPHAOP, tss_alphaop, (DWORD)D3DTOP_MODULATE);
            TSS_STORE(SB_TSS_ALPHAARG1, tss_alphaarg1, D3DTA_TEXTURE);
            TSS_STORE(SB_TSS_ALPHAARG2, tss_alphaarg2, D3DTA_CURRENT);
            return D3D_OK;
        }
        if (value >= (DWORD)D3DTBLEND_DECAL && value <= (DWORD)D3DTBLEND_ADD) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_MIPMAPLODBIAS: {
        float bias;
        copy_bytes(&bias, &value, 4u);
        if (!g9d3d_float_is_finite(bias)) return DDERR_INVALIDPARAMS;
        TSS_STORE(SB_TSS_MIPMAPLODBIAS, tss_mip_lod_bias, bias);
        return D3D_OK;
    }

    case D3DRENDERSTATE_ANISOTROPY:
        if (value == 1u) return D3D_OK;
        return (value == 0u) ? DDERR_INVALIDPARAMS : DDERR_UNSUPPORTED;

    case D3DRENDERSTATE_TEXTUREFACTOR:
        RS_STORE(SB_RS_TEXTUREFACTOR, texture_factor, value);
        return D3D_OK;

    case D3DRENDERSTATE_TEXTUREPERSPECTIVE:
        RS_STORE(SB_RS_PERSPECTIVE, perspective, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_FOGENABLE:
        RS_STORE(SB_RS_FOGENABLE, fog_enable, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_FOGCOLOR:
        RS_STORE(SB_RS_FOGCOLOR, fog_color, value);
        return D3D_OK;

    case D3DRENDERSTATE_FOGSTART:
    case D3DRENDERSTATE_FOGEND: {
        float distance;
        copy_bytes(&distance, &value, 4u);
        if (!g9d3d_float_is_finite(distance)) return DDERR_INVALIDPARAMS;
        if (state == D3DRENDERSTATE_FOGSTART) {
            RS_STORE(SB_RS_FOGSTART, fog_start, distance);
        } else {
            RS_STORE(SB_RS_FOGEND, fog_end, distance);
        }
        return D3D_OK;
    }

    case D3DRENDERSTATE_FOGDENSITY: {
        float density;
        copy_bytes(&density, &value, 4u);
        if (!g9d3d_float_is_finite(density) || density < 0.0f) return DDERR_INVALIDPARAMS;
        RS_STORE(SB_RS_FOGDENSITY, fog_density, density);
        return D3D_OK;
    }

    case D3DRENDERSTATE_FOGVERTEXMODE:
        if (value > (DWORD)D3DFOG_LINEAR) return DDERR_INVALIDPARAMS;
        RS_STORE(SB_RS_FOGVERTEXMODE, fog_mode, value);
        return D3D_OK;

    case D3DRENDERSTATE_RANGEFOGENABLE:
        RS_STORE(SB_RS_RANGEFOG, range_fog, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_FOGTABLEMODE:
        if (value == (DWORD)D3DFOG_NONE) {
            return D3D_OK;
        }
        if (value <= (DWORD)D3DFOG_LINEAR) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_ANTIALIAS:
        if (value == (DWORD)D3DANTIALIAS_NONE) {
            return D3D_OK;
        }
        if (value <= (DWORD)D3DANTIALIAS_SORTINDEPENDENT) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_VERTEXBLEND:
        if (value == (DWORD)D3DVBLEND_DISABLE) {
            return D3D_OK;
        }
        if (value <= (DWORD)D3DVBLEND_3WEIGHTS) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DRENDERSTATE_COLORVERTEX:
        RS_STORE(SB_RS_COLORVERTEX, color_vertex, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_AMBIENT:
        RS_STORE(SB_RS_AMBIENT, ambient, value);
        return D3D_OK;

    case D3DRENDERSTATE_NORMALIZENORMALS:
        RS_STORE(SB_RS_NORMALIZE, normalize, (value != 0u) ? 1u : 0u);
        return D3D_OK;

    case D3DRENDERSTATE_DIFFUSEMATERIALSOURCE:
        if (value > (DWORD)D3DMCS_COLOR2) return DDERR_INVALIDPARAMS;
        RS_STORE(SB_RS_DIFFUSE_SRC, diffuse_source, value);
        return D3D_OK;

    case D3DRENDERSTATE_AMBIENTMATERIALSOURCE:
        if (value > (DWORD)D3DMCS_COLOR2) return DDERR_INVALIDPARAMS;
        RS_STORE(SB_RS_AMBIENT_SRC, ambient_source, value);
        return D3D_OK;

    case D3DRENDERSTATE_EMISSIVEMATERIALSOURCE:
        if (value > (DWORD)D3DMCS_COLOR2) return DDERR_INVALIDPARAMS;
        RS_STORE(SB_RS_EMISSIVE_SRC, emissive_source, value);
        return D3D_OK;

    case D3DRENDERSTATE_SUBPIXEL:
        return (value != 0u) ? D3D_OK : DDERR_UNSUPPORTED;

    case D3DRENDERSTATE_ROP2:
        return (value == (DWORD)R2_COPYPEN) ? D3D_OK : DDERR_UNSUPPORTED;

    case D3DRENDERSTATE_PLANEMASK:
        return (value == 0xFFFFFFFFu) ? D3D_OK : DDERR_UNSUPPORTED;

    case D3DRENDERSTATE_STENCILENABLE:
    case D3DRENDERSTATE_SPECULARENABLE:
    case D3DRENDERSTATE_COLORKEYENABLE:
    case D3DRENDERSTATE_COLORKEYBLENDENABLE:
    case D3DRENDERSTATE_DITHERENABLE:
    case D3DRENDERSTATE_EDGEANTIALIAS:
    case D3DRENDERSTATE_STIPPLEDALPHA:
    case D3DRENDERSTATE_EXTENTS:
    case D3DRENDERSTATE_MONOENABLE:
    case D3DRENDERSTATE_WRAPU:
    case D3DRENDERSTATE_WRAPV:
    case D3DRENDERSTATE_WRAP0:
    case D3DRENDERSTATE_WRAP1:
    case D3DRENDERSTATE_WRAP2:
    case D3DRENDERSTATE_WRAP3:
    case D3DRENDERSTATE_WRAP4:
    case D3DRENDERSTATE_WRAP5:
    case D3DRENDERSTATE_WRAP6:
    case D3DRENDERSTATE_WRAP7:
        return (value == 0u) ? D3D_OK : DDERR_UNSUPPORTED;

    default:
        return DDERR_UNSUPPORTED;
    }

#undef RS_STORE
#undef TSS_STORE
}

static HRESULT STDMETHODCALLTYPE dev_GetRenderState(
    IDirect3DDevice7 *This,
    D3DRENDERSTATETYPE state,
    LPDWORD value)
{
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL || value == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    switch (state) {
    case D3DRENDERSTATE_CULLMODE:
        *value = dev->cull_mode;
        return D3D_OK;
    case D3DRENDERSTATE_SHADEMODE:
        *value = dev->shade_mode;
        return D3D_OK;
    case D3DRENDERSTATE_FILLMODE:
        *value = dev->fill_mode;
        return D3D_OK;
    case D3DRENDERSTATE_ZENABLE:
        *value = dev->z_enable;
        return D3D_OK;
    case D3DRENDERSTATE_ZWRITEENABLE:
        *value = dev->z_write_enable;
        return D3D_OK;
    case D3DRENDERSTATE_ZFUNC:
        *value = dev->z_func;
        return D3D_OK;
    case D3DRENDERSTATE_ZBIAS:
        *value = dev->z_bias;
        return D3D_OK;
    case D3DRENDERSTATE_ALPHATESTENABLE:
        *value = dev->alpha_test;
        return D3D_OK;
    case D3DRENDERSTATE_ALPHAREF:
        *value = dev->alpha_ref;
        return D3D_OK;
    case D3DRENDERSTATE_ALPHAFUNC:
        *value = dev->alpha_func;
        return D3D_OK;
    case D3DRENDERSTATE_ALPHABLENDENABLE:
        *value = dev->alpha_blend_enable;
        return D3D_OK;
    case D3DRENDERSTATE_SRCBLEND:
        *value = dev->src_blend;
        return D3D_OK;
    case D3DRENDERSTATE_DESTBLEND:
        *value = dev->dest_blend;
        return D3D_OK;
    case D3DRENDERSTATE_CLIPPING:
        *value = dev->clipping;
        return D3D_OK;
    case D3DRENDERSTATE_CLIPPLANEENABLE:
        *value = dev->clip_plane_enable;
        return D3D_OK;
    case D3DRENDERSTATE_LIGHTING:
        *value = dev->lighting;
        return D3D_OK;
    case D3DRENDERSTATE_TEXTUREADDRESS:
    case D3DRENDERSTATE_TEXTUREADDRESSU:
        *value = dev->tss_address_u;
        return D3D_OK;
    case D3DRENDERSTATE_TEXTUREADDRESSV:
        *value = dev->tss_address_v;
        return D3D_OK;
    case D3DRENDERSTATE_TEXTUREMAG:
        *value = (dev->tss_magfilter == (DWORD)D3DTFG_LINEAR)
            ? (DWORD)D3DFILTER_LINEAR : (DWORD)D3DFILTER_NEAREST;
        return D3D_OK;
    case D3DRENDERSTATE_TEXTUREMIN:
        if (dev->tss_mipfilter == (DWORD)D3DTFP_POINT) {
            *value = (dev->tss_minfilter == (DWORD)D3DTFN_LINEAR)
                ? (DWORD)D3DFILTER_MIPLINEAR : (DWORD)D3DFILTER_MIPNEAREST;
        } else {
            *value = (dev->tss_minfilter == (DWORD)D3DTFN_LINEAR)
                ? (DWORD)D3DFILTER_LINEAR : (DWORD)D3DFILTER_NEAREST;
        }
        return D3D_OK;
    case D3DRENDERSTATE_TEXTUREMAPBLEND:
        if (dev->tss_colorop == (DWORD)D3DTOP_SELECTARG1 &&
            dev->tss_colorarg1 == (DWORD)D3DTA_TEXTURE) {
            *value = (DWORD)D3DTBLEND_DECAL;
        } else if (dev->tss_colorop == (DWORD)D3DTOP_MODULATE &&
                   dev->tss_alphaop == (DWORD)D3DTOP_MODULATE) {
            *value = (DWORD)D3DTBLEND_MODULATEALPHA;
        } else {
            *value = (DWORD)D3DTBLEND_MODULATE;
        }
        return D3D_OK;
    case D3DRENDERSTATE_MIPMAPLODBIAS:
        copy_bytes(value, &dev->tss_mip_lod_bias, 4u);
        return D3D_OK;
    case D3DRENDERSTATE_ANISOTROPY:
        *value = 1u;
        return D3D_OK;
    case D3DRENDERSTATE_TEXTUREFACTOR:
        *value = dev->texture_factor;
        return D3D_OK;
    case D3DRENDERSTATE_COLORVERTEX:
        *value = dev->color_vertex;
        return D3D_OK;
    case D3DRENDERSTATE_AMBIENT:
        *value = dev->ambient;
        return D3D_OK;
    case D3DRENDERSTATE_NORMALIZENORMALS:
        *value = dev->normalize;
        return D3D_OK;
    case D3DRENDERSTATE_DIFFUSEMATERIALSOURCE:
        *value = dev->diffuse_source;
        return D3D_OK;
    case D3DRENDERSTATE_AMBIENTMATERIALSOURCE:
        *value = dev->ambient_source;
        return D3D_OK;
    case D3DRENDERSTATE_EMISSIVEMATERIALSOURCE:
        *value = dev->emissive_source;
        return D3D_OK;
    case D3DRENDERSTATE_TEXTUREPERSPECTIVE: *value = dev->perspective; return D3D_OK;
    case D3DRENDERSTATE_FOGENABLE: *value = dev->fog_enable; return D3D_OK;
    case D3DRENDERSTATE_FOGCOLOR: *value = dev->fog_color; return D3D_OK;
    case D3DRENDERSTATE_FOGVERTEXMODE: *value = dev->fog_mode; return D3D_OK;
    case D3DRENDERSTATE_RANGEFOGENABLE: *value = dev->range_fog; return D3D_OK;
    case D3DRENDERSTATE_FOGSTART: copy_bytes(value, &dev->fog_start, 4u); return D3D_OK;
    case D3DRENDERSTATE_FOGEND: copy_bytes(value, &dev->fog_end, 4u); return D3D_OK;
    case D3DRENDERSTATE_FOGDENSITY: copy_bytes(value, &dev->fog_density, 4u); return D3D_OK;
    case D3DRENDERSTATE_SUBPIXEL: *value = 1u; return D3D_OK;
    case D3DRENDERSTATE_ROP2: *value = (DWORD)R2_COPYPEN; return D3D_OK;
    case D3DRENDERSTATE_PLANEMASK: *value = 0xFFFFFFFFu; return D3D_OK;
    case D3DRENDERSTATE_FOGTABLEMODE:
    case D3DRENDERSTATE_ANTIALIAS:
    case D3DRENDERSTATE_VERTEXBLEND:
    case D3DRENDERSTATE_STENCILENABLE:
    case D3DRENDERSTATE_SPECULARENABLE:
    case D3DRENDERSTATE_COLORKEYENABLE:
    case D3DRENDERSTATE_COLORKEYBLENDENABLE:
    case D3DRENDERSTATE_DITHERENABLE:
    case D3DRENDERSTATE_EDGEANTIALIAS:
    case D3DRENDERSTATE_STIPPLEDALPHA:
    case D3DRENDERSTATE_EXTENTS:
    case D3DRENDERSTATE_MONOENABLE:
    case D3DRENDERSTATE_WRAPU:
    case D3DRENDERSTATE_WRAPV:
    case D3DRENDERSTATE_WRAP0:
    case D3DRENDERSTATE_WRAP1:
    case D3DRENDERSTATE_WRAP2:
    case D3DRENDERSTATE_WRAP3:
    case D3DRENDERSTATE_WRAP4:
    case D3DRENDERSTATE_WRAP5:
    case D3DRENDERSTATE_WRAP6:
    case D3DRENDERSTATE_WRAP7:
        *value = 0u;
        return D3D_OK;
    default:
        return DDERR_UNSUPPORTED;
    }
}

static HRESULT STDMETHODCALLTYPE dev_DrawPrimitive(
    IDirect3DDevice7 *This,
    D3DPRIMITIVETYPE primitive_type,
    DWORD fvf,
    void *vertices,
    DWORD vertex_count,
    DWORD flags)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DVertexSource src;

    if (dev == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    src.interleaved = (const BYTE *)vertices;
    src.strided = NULL;
    return draw_triangles(dev, primitive_type, fvf, &src, vertex_count,
                          NULL, vertex_count, flags);
}

static HRESULT STDMETHODCALLTYPE dev_DrawIndexedPrimitive(
    IDirect3DDevice7 *This,
    D3DPRIMITIVETYPE primitive_type,
    DWORD fvf,
    void *vertices,
    DWORD vertex_count,
    WORD *indices,
    DWORD index_count,
    DWORD flags)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DVertexSource src;

    if (dev == NULL || indices == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    src.interleaved = (const BYTE *)vertices;
    src.strided = NULL;
    return draw_triangles(dev, primitive_type, fvf, &src, vertex_count,
                          indices, index_count, flags);
}

static HRESULT STDMETHODCALLTYPE dev_DrawPrimitiveStrided(
    IDirect3DDevice7 *This,
    D3DPRIMITIVETYPE primitive_type,
    DWORD fvf,
    D3DDRAWPRIMITIVESTRIDEDDATA *strided_data,
    DWORD vertex_count,
    DWORD flags)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DVertexSource src;

    if (dev == NULL || strided_data == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    src.interleaved = NULL;
    src.strided = strided_data;
    return draw_triangles(dev, primitive_type, fvf, &src, vertex_count,
                          NULL, vertex_count, flags);
}

static HRESULT STDMETHODCALLTYPE dev_DrawIndexedPrimitiveStrided(
    IDirect3DDevice7 *This,
    D3DPRIMITIVETYPE primitive_type,
    DWORD fvf,
    D3DDRAWPRIMITIVESTRIDEDDATA *strided_data,
    DWORD vertex_count,
    WORD *indices,
    DWORD index_count,
    DWORD flags)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DVertexSource src;

    if (dev == NULL || strided_data == NULL || indices == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    src.interleaved = NULL;
    src.strided = strided_data;
    return draw_triangles(dev, primitive_type, fvf, &src, vertex_count,
                          indices, index_count, flags);
}

static HRESULT STDMETHODCALLTYPE dev_ValidateDevice(
    IDirect3DDevice7 *This,
    LPDWORD lpdwPasses)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DDrawState state;
    HRESULT hr;

    if (dev == NULL || lpdwPasses == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = resolve_draw_state(dev, &state);
    if (FAILED(hr)) {
        *lpdwPasses = 0u;
        return hr;
    }
    *lpdwPasses = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetTexture(
    IDirect3DDevice7 *This,
    DWORD stage,
    IDirectDrawSurface7 **surface)
{
    G9D3DDevice7 *dev = device_from_iface(This);

    if (surface == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *surface = NULL;
    if (dev == NULL || stage >= G9D3D_MAX_STAGES) {
        return DDERR_INVALIDPARAMS;
    }
    if (stage != 0u) {
        return DDERR_UNSUPPORTED;
    }
    if (dev->tex0 != NULL) {
        IDirectDrawSurface7_AddRef(dev->tex0);
        *surface = dev->tex0;
    }
    return D3D_OK;
}

static HRESULT decode_surface_level(
    IDirectDrawSurface7 *surface,
    const DDSURFACEDESC2 *ddsd,
    DWORD fmt,
    DWORD w,
    DWORD h,
    unsigned *dst)
{
    DDSURFACEDESC2 lock_desc;
    DWORD bpp = tex_fmt_bpp(fmt);
    LONG pitch;
    const BYTE *src_base;
    DWORD x, y;
    HRESULT hr;

    zero_bytes(&lock_desc, (DWORD)sizeof(lock_desc));
    lock_desc.dwSize = (DWORD)sizeof(lock_desc);
    hr = IDirectDrawSurface7_Lock(surface, NULL, &lock_desc,
                                  (DWORD)(DDLOCK_READONLY | DDLOCK_WAIT), NULL);
    if (FAILED(hr)) {
        return hr;
    }

    if ((lock_desc.dwFlags & DDSD_PITCH) != 0u || lock_desc.lPitch != 0) {
        pitch = lock_desc.lPitch;
    } else if ((ddsd->dwFlags & DDSD_PITCH) != 0u) {
        pitch = ddsd->lPitch;
    } else {
        pitch = (LONG)(w * bpp);
    }

    if (lock_desc.lpSurface == NULL ||
        pitch < (LONG)(w * bpp) ||
        (DWORD)pitch > G9D3D_TEX_MAX_PITCH) {
        (void)IDirectDrawSurface7_Unlock(surface, NULL);
        return DDERR_INVALIDPARAMS;
    }

    src_base = (const BYTE *)lock_desc.lpSurface;
    for (y = 0u; y < h; ++y) {
        const BYTE *row = src_base + y * (DWORD)pitch;
        unsigned *dst_row = &dst[y * w];
        for (x = 0u; x < w; ++x) {
            dst_row[x] = unpack_tex_pixel(fmt, row + x * bpp);
        }
    }

    return IDirectDrawSurface7_Unlock(surface, NULL);
}

static HRESULT query_next_mipmap(
    IDirectDrawSurface7 *cur,
    DWORD level_idx,
    DWORD declared_mips,
    IDirectDrawSurface7 **out_next)
{
    DDSCAPS2 caps;
    HRESULT hr;

    *out_next = NULL;
    zero_bytes(&caps, (DWORD)sizeof(caps));
    caps.dwCaps = (DWORD)(DDSCAPS_TEXTURE | DDSCAPS_MIPMAP);
    hr = IDirectDrawSurface7_GetAttachedSurface(cur, &caps, out_next);
    if (hr == DDERR_NOTFOUND && level_idx == 1u && declared_mips > 1u) {
        caps.dwCaps2 = DDSCAPS2_MIPMAPSUBLEVEL;
        hr = IDirectDrawSurface7_GetAttachedSurface(cur, &caps, out_next);
    }
    return hr;
}

static HRESULT apply_texture(G9D3DDevice7 *dev, IDirectDrawSurface7 *surface) {
    DDSURFACEDESC2 ddsd;
    DWORD fmt;
    DWORD w, h;
    DWORD has_alpha;
    DWORD declared_mips;
    int is_mipmap;
    DWORD next_bank;
    DWORD mip_w[G9D3D_MAX_MIP_LEVELS];
    DWORD mip_h[G9D3D_MAX_MIP_LEVELS];
    DWORD mip_off[G9D3D_MAX_MIP_LEVELS];
    IDirectDrawSurface7 *seen[G9D3D_MAX_MIP_LEVELS];
    DWORD levels = 0u;
    DWORD off = 0u;
    IDirectDrawSurface7 *old_tex;
    HRESULT hr;

    if (surface == NULL) {
        old_tex = dev->tex0;
        dev->tex0 = NULL;
        dev->tex0_w = 0u;
        dev->tex0_h = 0u;
        dev->tex0_has_alpha = 0u;
        dev->tex0_levels = 0u;
        dev->tex0_gpu_level = 0u;
        zero_bytes(dev->tex0_mip_ptrs, (DWORD)sizeof(dev->tex0_mip_ptrs));
        if (old_tex != NULL) {
            IDirectDrawSurface7_Release(old_tex);
        }
        return D3D_OK;
    }

    if (surface->lpVtbl == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    zero_bytes(&ddsd, (DWORD)sizeof(ddsd));
    ddsd.dwSize = (DWORD)sizeof(ddsd);
    hr = IDirectDrawSurface7_GetSurfaceDesc(surface, &ddsd);
    if (FAILED(hr)) {
        return hr;
    }

    if ((ddsd.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) !=
        (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) {
        return DDERR_INVALIDPARAMS;
    }
    declared_mips = ((ddsd.dwFlags & DDSD_MIPMAPCOUNT) != 0u) ? ddsd.dwMipMapCount : 0u;
    if ((ddsd.dwFlags & DDSD_MIPMAPCOUNT) != 0u && declared_mips == 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((ddsd.dwFlags & DDSD_CAPS) != 0u) {
        if ((ddsd.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP) != 0u) {
            return DDERR_UNSUPPORTED;
        }
        if ((ddsd.ddsCaps.dwCaps & DDSCAPS_ZBUFFER) != 0u) {
            return DDERR_INVALIDPARAMS;
        }
    }

    w = ddsd.dwWidth;
    h = ddsd.dwHeight;
    if (w == 0u || h == 0u || w > G9D3D_MAX_TEX_DIM || h > G9D3D_MAX_TEX_DIM) {
        return D3DERR_TEXTURE_BADSIZE;
    }

    fmt = classify_tex_pixel_format(&ddsd.ddpfPixelFormat);
    if (fmt == G9D3D_TEXFMT_NONE) {
        return D3DERR_WRONGTEXTUREFORMAT;
    }
    has_alpha = tex_fmt_has_alpha(fmt);

    next_bank = dev->tex0_bank ^ 1u;
    hr = decode_surface_level(surface, &ddsd, fmt, w, h, &g_tex_banks[next_bank][0]);
    if (FAILED(hr)) {
        return hr;
    }

    mip_w[0] = w;
    mip_h[0] = h;
    mip_off[0] = 0u;
    seen[0] = surface;
    levels = 1u;
    off = w * h;

    is_mipmap = (((ddsd.dwFlags & DDSD_CAPS) != 0u &&
                  (ddsd.ddsCaps.dwCaps & DDSCAPS_MIPMAP) != 0u) ||
                 declared_mips > 1u) ? 1 : 0;

    if (is_mipmap) {
        IDirectDrawSurface7 *cur = surface;
        DWORD cw = w;
        DWORD ch = h;

        while ((declared_mips == 0u || levels < declared_mips) &&
               (cw > 1u || ch > 1u) &&
               levels < G9D3D_MAX_MIP_LEVELS) {
            IDirectDrawSurface7 *next = NULL;
            DDSURFACEDESC2 sub_desc;
            DWORD ew = (cw > 1u) ? (cw >> 1) : 1u;
            DWORD eh = (ch > 1u) ? (ch >> 1) : 1u;
            DWORD k;

            hr = query_next_mipmap(cur, levels, declared_mips, &next);
            if (hr == DDERR_NOTFOUND) {
                if (declared_mips > 1u && levels < declared_mips) {
                    if (cur != surface) IDirectDrawSurface7_Release(cur);
                    return DDERR_INVALIDPARAMS;
                }
                break;
            }
            if (FAILED(hr) || next == NULL || next->lpVtbl == NULL) {
                if (next != NULL) IDirectDrawSurface7_Release(next);
                if (cur != surface) IDirectDrawSurface7_Release(cur);
                return FAILED(hr) ? hr : DDERR_INVALIDPARAMS;
            }

            /* Reject cyclic attachment chains. */
            for (k = 0u; k < levels; ++k) {
                if (seen[k] == next) {
                    IDirectDrawSurface7_Release(next);
                    if (cur != surface) IDirectDrawSurface7_Release(cur);
                    return DDERR_INVALIDPARAMS;
                }
            }

            zero_bytes(&sub_desc, (DWORD)sizeof(sub_desc));
            sub_desc.dwSize = (DWORD)sizeof(sub_desc);
            hr = IDirectDrawSurface7_GetSurfaceDesc(next, &sub_desc);
            if (FAILED(hr) ||
                (sub_desc.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) !=
                    (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) ||
                sub_desc.dwWidth != ew || sub_desc.dwHeight != eh ||
                classify_tex_pixel_format(&sub_desc.ddpfPixelFormat) != fmt ||
                off + ew * eh > G9D3D_MIP_BANK_TEXELS) {
                IDirectDrawSurface7_Release(next);
                if (cur != surface) IDirectDrawSurface7_Release(cur);
                return FAILED(hr) ? hr : DDERR_INVALIDPARAMS;
            }

            hr = decode_surface_level(next, &sub_desc, fmt, ew, eh,
                                      &g_tex_banks[next_bank][off]);
            if (FAILED(hr)) {
                IDirectDrawSurface7_Release(next);
                if (cur != surface) IDirectDrawSurface7_Release(cur);
                return hr;
            }

            mip_w[levels] = ew;
            mip_h[levels] = eh;
            mip_off[levels] = off;
            seen[levels] = next;
            off += ew * eh;
            ++levels;

            if (cur != surface) {
                IDirectDrawSurface7_Release(cur);
            }
            cur = next;
            cw = ew;
            ch = eh;
        }
        if (cur != surface) {
            IDirectDrawSurface7_Release(cur);
        }
        if (declared_mips > 1u && levels != declared_mips) {
            return DDERR_INVALIDPARAMS;
        }
    }

    if (!g9_texture((unsigned)w, (unsigned)h, &g_tex_banks[next_bank][0])) {
        return DDERR_GENERIC;
    }

    /* AddRef new texture before releasing old texture so self-rebind is safe. */
    IDirectDrawSurface7_AddRef(surface);
    old_tex = dev->tex0;
    dev->tex0 = surface;
    dev->tex0_w = w;
    dev->tex0_h = h;
    dev->tex0_has_alpha = has_alpha;
    dev->tex0_bank = next_bank;
    dev->tex0_levels = levels;
    dev->tex0_gpu_level = 0u;
    {
        DWORD i;
        zero_bytes(dev->tex0_mip_ptrs, (DWORD)sizeof(dev->tex0_mip_ptrs));
        for (i = 0u; i < levels; ++i) {
            dev->tex0_mip_w[i] = mip_w[i];
            dev->tex0_mip_h[i] = mip_h[i];
            dev->tex0_mip_off[i] = mip_off[i];
            dev->tex0_mip_ptrs[i] = (const void *)seen[i];
        }
    }
    if (old_tex != NULL) {
        IDirectDrawSurface7_Release(old_tex);
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_SetTexture(
    IDirect3DDevice7 *This,
    DWORD stage,
    IDirectDrawSurface7 *surface)
{
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL || stage >= G9D3D_MAX_STAGES) {
        return DDERR_INVALIDPARAMS;
    }
    if (stage != 0u) {
        return DDERR_UNSUPPORTED;
    }
    if (dev->recording_sb != 0u) {
        if (surface != NULL && surface->lpVtbl == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        sb_set_tex0(&g_sb_rec, surface);
        return D3D_OK;
    }
    return apply_texture(dev, surface);
}

static HRESULT STDMETHODCALLTYPE dev_GetTextureStageState(
    IDirect3DDevice7 *This,
    DWORD stage,
    D3DTEXTURESTAGESTATETYPE type,
    LPDWORD state)
{
    G9D3DDevice7 *dev = device_from_iface(This);

    if (dev == NULL || state == NULL || stage >= G9D3D_MAX_STAGES) {
        return DDERR_INVALIDPARAMS;
    }
    if (stage != 0u) {
        if (type == D3DTSS_COLOROP || type == D3DTSS_ALPHAOP) {
            *state = (DWORD)D3DTOP_DISABLE;
            return D3D_OK;
        }
        return DDERR_UNSUPPORTED;
    }

    switch (type) {
    case D3DTSS_COLOROP:
        *state = dev->tss_colorop;
        return D3D_OK;
    case D3DTSS_COLORARG1:
        *state = dev->tss_colorarg1;
        return D3D_OK;
    case D3DTSS_COLORARG2:
        *state = dev->tss_colorarg2;
        return D3D_OK;
    case D3DTSS_ALPHAOP:
        *state = dev->tss_alphaop;
        return D3D_OK;
    case D3DTSS_ALPHAARG1:
        *state = dev->tss_alphaarg1;
        return D3D_OK;
    case D3DTSS_ALPHAARG2:
        *state = dev->tss_alphaarg2;
        return D3D_OK;
    case D3DTSS_TEXCOORDINDEX:
        *state = dev->tss_texcoord_index;
        return D3D_OK;
    case D3DTSS_ADDRESS:
    case D3DTSS_ADDRESSU:
        *state = dev->tss_address_u;
        return D3D_OK;
    case D3DTSS_ADDRESSV:
        *state = dev->tss_address_v;
        return D3D_OK;
    case D3DTSS_MAGFILTER:
        *state = dev->tss_magfilter;
        return D3D_OK;
    case D3DTSS_MINFILTER:
        *state = dev->tss_minfilter;
        return D3D_OK;
    case D3DTSS_MIPFILTER:
        *state = dev->tss_mipfilter;
        return D3D_OK;
    case D3DTSS_MAXMIPLEVEL:
        *state = dev->tss_max_mip_level;
        return D3D_OK;
    case D3DTSS_MIPMAPLODBIAS:
        copy_bytes(state, &dev->tss_mip_lod_bias, 4u);
        return D3D_OK;
    case D3DTSS_MAXANISOTROPY:
        *state = 1u;
        return D3D_OK;
    case D3DTSS_TEXTURETRANSFORMFLAGS:
        *state = dev->tss_tex_transform;
        return D3D_OK;
    case D3DTSS_BUMPENVMAT00:
    case D3DTSS_BUMPENVMAT01:
    case D3DTSS_BUMPENVMAT10:
    case D3DTSS_BUMPENVMAT11:
    case D3DTSS_BORDERCOLOR:
    case D3DTSS_BUMPENVLSCALE:
    case D3DTSS_BUMPENVLOFFSET:
        return DDERR_UNSUPPORTED;
    default:
        return DDERR_INVALIDPARAMS;
    }
}

static HRESULT STDMETHODCALLTYPE dev_SetTextureStageState(
    IDirect3DDevice7 *This,
    DWORD stage,
    D3DTEXTURESTAGESTATETYPE type,
    DWORD state)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    HRESULT hr;
    int rec;

    if (dev == NULL || stage >= G9D3D_MAX_STAGES) {
        return DDERR_INVALIDPARAMS;
    }
    if (stage != 0u) {
        if ((type == D3DTSS_COLOROP || type == D3DTSS_ALPHAOP) &&
            state == (DWORD)D3DTOP_DISABLE) {
            return D3D_OK;
        }
        return DDERR_UNSUPPORTED;
    }
    rec = (dev->recording_sb != 0u);

#define TSS_SET(bit, field, val) do { \
    if (rec) { g_sb_rec.field = (val); g_sb_rec.tss_mask |= (bit); } \
    else { dev->field = (val); } \
} while (0)

    switch (type) {
    case D3DTSS_COLOROP:
        hr = validate_tex_op(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_COLOROP, tss_colorop, state);
        }
        return hr;

    case D3DTSS_COLORARG1:
        hr = validate_tex_arg(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_COLORARG1, tss_colorarg1, state);
        }
        return hr;

    case D3DTSS_COLORARG2:
        hr = validate_tex_arg(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_COLORARG2, tss_colorarg2, state);
        }
        return hr;

    case D3DTSS_ALPHAOP:
        hr = validate_tex_op(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_ALPHAOP, tss_alphaop, state);
        }
        return hr;

    case D3DTSS_ALPHAARG1:
        hr = validate_tex_arg(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_ALPHAARG1, tss_alphaarg1, state);
        }
        return hr;

    case D3DTSS_ALPHAARG2:
        hr = validate_tex_arg(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_ALPHAARG2, tss_alphaarg2, state);
        }
        return hr;

    case D3DTSS_TEXCOORDINDEX: {
        DWORD idx = state & 0x0000FFFFu;
        DWORD gen = state & 0xFFFF0000u;
        if (idx < G9D3D_MAX_STAGES &&
            (gen == D3DTSS_TCI_PASSTHRU ||
             gen == D3DTSS_TCI_CAMERASPACENORMAL ||
             gen == D3DTSS_TCI_CAMERASPACEPOSITION ||
             gen == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR)) {
            TSS_SET(SB_TSS_TEXCOORDINDEX, tss_texcoord_index, state);
            return D3D_OK;
        }
        return DDERR_INVALIDPARAMS;
    }

    case D3DTSS_ADDRESS:
        hr = validate_tex_address(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_ADDRESSU, tss_address_u, state);
            TSS_SET(SB_TSS_ADDRESSV, tss_address_v, state);
        }
        return hr;

    case D3DTSS_ADDRESSU:
        hr = validate_tex_address(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_ADDRESSU, tss_address_u, state);
        }
        return hr;

    case D3DTSS_ADDRESSV:
        hr = validate_tex_address(state);
        if (SUCCEEDED(hr)) {
            TSS_SET(SB_TSS_ADDRESSV, tss_address_v, state);
        }
        return hr;

    case D3DTSS_MAGFILTER:
        if (state == (DWORD)D3DTFG_POINT || state == (DWORD)D3DTFG_LINEAR) {
            TSS_SET(SB_TSS_MAGFILTER, tss_magfilter, state);
            return D3D_OK;
        }
        if (state >= (DWORD)D3DTFG_POINT && state <= (DWORD)D3DTFG_ANISOTROPIC) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DTSS_MINFILTER:
        if (state == (DWORD)D3DTFN_POINT || state == (DWORD)D3DTFN_LINEAR) {
            TSS_SET(SB_TSS_MINFILTER, tss_minfilter, state);
            return D3D_OK;
        }
        if (state >= (DWORD)D3DTFN_POINT && state <= (DWORD)D3DTFN_ANISOTROPIC) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DTSS_MIPFILTER:
        if (state == (DWORD)D3DTFP_NONE || state == (DWORD)D3DTFP_POINT) {
            TSS_SET(SB_TSS_MIPFILTER, tss_mipfilter, state);
            return D3D_OK;
        }
        if (state == (DWORD)D3DTFP_LINEAR) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;

    case D3DTSS_MAXMIPLEVEL:
        TSS_SET(SB_TSS_MAXMIPLEVEL, tss_max_mip_level, state);
        return D3D_OK;

    case D3DTSS_MIPMAPLODBIAS: {
        float bias;
        copy_bytes(&bias, &state, 4u);
        if (!g9d3d_float_is_finite(bias)) return DDERR_INVALIDPARAMS;
        TSS_SET(SB_TSS_MIPMAPLODBIAS, tss_mip_lod_bias, bias);
        return D3D_OK;
    }

    case D3DTSS_MAXANISOTROPY:
        if (state == 1u) {
            return D3D_OK;
        }
        return (state == 0u) ? DDERR_INVALIDPARAMS : DDERR_UNSUPPORTED;

    case D3DTSS_TEXTURETRANSFORMFLAGS: {
        DWORD count = state & ~(DWORD)D3DTTFF_PROJECTED;
        if (state == (DWORD)D3DTTFF_DISABLE || state == (DWORD)D3DTTFF_COUNT2) {
            TSS_SET(SB_TSS_TEXXFORM, tss_tex_transform, state);
            return D3D_OK;
        }
        if (count <= (DWORD)D3DTTFF_COUNT4) {
            return DDERR_UNSUPPORTED;
        }
        return DDERR_INVALIDPARAMS;
    }

    case D3DTSS_BUMPENVMAT00:
    case D3DTSS_BUMPENVMAT01:
    case D3DTSS_BUMPENVMAT10:
    case D3DTSS_BUMPENVMAT11:
    case D3DTSS_BORDERCOLOR:
    case D3DTSS_BUMPENVLSCALE:
    case D3DTSS_BUMPENVLOFFSET:
        return DDERR_UNSUPPORTED;

    default:
        return DDERR_INVALIDPARAMS;
    }

#undef TSS_SET
}

static HRESULT STDMETHODCALLTYPE dev_SetClipPlane(
    IDirect3DDevice7 *This,
    DWORD idx,
    D3DVALUE *plane_eq)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    float eq[4];
    DWORD k;

    if (dev == NULL || plane_eq == NULL || idx >= G9D3D_MAX_CLIPPLANES) {
        return DDERR_INVALIDPARAMS;
    }
    for (k = 0u; k < 4u; ++k) {
        eq[k] = (float)plane_eq[k];
        if (!g9d3d_float_is_finite(eq[k])) {
            return DDERR_INVALIDPARAMS;
        }
    }
    if (sb_record_clip_plane(dev, idx, eq)) {
        return D3D_OK;
    }
    for (k = 0u; k < 4u; ++k) {
        dev->clip_planes[idx][k] = eq[k];
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_GetClipPlane(
    IDirect3DDevice7 *This,
    DWORD idx,
    D3DVALUE *plane_eq)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    DWORD k;

    if (dev == NULL || plane_eq == NULL || idx >= G9D3D_MAX_CLIPPLANES) {
        return DDERR_INVALIDPARAMS;
    }
    for (k = 0u; k < 4u; ++k) {
        plane_eq[k] = (D3DVALUE)dev->clip_planes[idx][k];
    }
    return D3D_OK;
}

static HRESULT copy_surface_rect_raw(
    IDirectDrawSurface7 *dst_surf,
    DWORD dx,
    DWORD dy,
    IDirectDrawSurface7 *src_surf,
    DWORD sx,
    DWORD sy,
    DWORD rw,
    DWORD rh,
    DWORD bpp)
{
    DDSURFACEDESC2 sdesc, ddesc;
    HRESULT hr;
    DWORD row_bytes = rw * bpp;

    if (dst_surf == src_surf) {
        BYTE *base;
        DWORD pitch, y;
        zero_bytes(&ddesc, (DWORD)sizeof(ddesc));
        ddesc.dwSize = (DWORD)sizeof(ddesc);
        hr = IDirectDrawSurface7_Lock(dst_surf, NULL, &ddesc, DDLOCK_WAIT, NULL);
        if (FAILED(hr)) return hr;
        if (ddesc.lpSurface == NULL || ddesc.lPitch < (LONG)((dx + rw) * bpp) ||
            ddesc.lPitch < (LONG)((sx + rw) * bpp) ||
            (DWORD)ddesc.lPitch > G9D3D_TEX_MAX_PITCH) {
            (void)IDirectDrawSurface7_Unlock(dst_surf, NULL);
            return DDERR_INVALIDPARAMS;
        }
        base = (BYTE *)ddesc.lpSurface;
        pitch = (DWORD)ddesc.lPitch;
        if (dy > sy) {
            for (y = rh; y > 0u; --y) {
                BYTE *d = base + (dy + y - 1u) * pitch + dx * bpp;
                const BYTE *s = base + (sy + y - 1u) * pitch + sx * bpp;
                if (dx > sx) {
                    DWORD k;
                    for (k = row_bytes; k > 0u; --k) d[k - 1u] = s[k - 1u];
                } else {
                    copy_bytes(d, s, row_bytes);
                }
            }
        } else {
            for (y = 0u; y < rh; ++y) {
                BYTE *d = base + (dy + y) * pitch + dx * bpp;
                const BYTE *s = base + (sy + y) * pitch + sx * bpp;
                if (dy == sy && dx > sx) {
                    DWORD k;
                    for (k = row_bytes; k > 0u; --k) d[k - 1u] = s[k - 1u];
                } else {
                    copy_bytes(d, s, row_bytes);
                }
            }
        }
        return IDirectDrawSurface7_Unlock(dst_surf, NULL);
    }

    zero_bytes(&sdesc, (DWORD)sizeof(sdesc));
    sdesc.dwSize = (DWORD)sizeof(sdesc);
    hr = IDirectDrawSurface7_Lock(src_surf, NULL, &sdesc,
                                  (DWORD)(DDLOCK_READONLY | DDLOCK_WAIT), NULL);
    if (FAILED(hr)) return hr;

    zero_bytes(&ddesc, (DWORD)sizeof(ddesc));
    ddesc.dwSize = (DWORD)sizeof(ddesc);
    hr = IDirectDrawSurface7_Lock(dst_surf, NULL, &ddesc, DDLOCK_WAIT, NULL);
    if (FAILED(hr)) {
        (void)IDirectDrawSurface7_Unlock(src_surf, NULL);
        return hr;
    }

    if (sdesc.lpSurface == NULL || ddesc.lpSurface == NULL ||
        sdesc.lPitch < (LONG)((sx + rw) * bpp) ||
        ddesc.lPitch < (LONG)((dx + rw) * bpp) ||
        (DWORD)sdesc.lPitch > G9D3D_TEX_MAX_PITCH ||
        (DWORD)ddesc.lPitch > G9D3D_TEX_MAX_PITCH) {
        (void)IDirectDrawSurface7_Unlock(dst_surf, NULL);
        (void)IDirectDrawSurface7_Unlock(src_surf, NULL);
        return DDERR_INVALIDPARAMS;
    }

    {
        const BYTE *sb = (const BYTE *)sdesc.lpSurface;
        BYTE *db = (BYTE *)ddesc.lpSurface;
        DWORD sp = (DWORD)sdesc.lPitch;
        DWORD dp = (DWORD)ddesc.lPitch;
        DWORD y;
        for (y = 0u; y < rh; ++y) {
            copy_bytes(db + (dy + y) * dp + dx * bpp,
                       sb + (sy + y) * sp + sx * bpp,
                       row_bytes);
        }
    }

    {
        HRESULT hr_d = IDirectDrawSurface7_Unlock(dst_surf, NULL);
        HRESULT hr_s = IDirectDrawSurface7_Unlock(src_surf, NULL);
        return FAILED(hr_d) ? hr_d : hr_s;
    }
}

static HRESULT STDMETHODCALLTYPE dev_Load(
    IDirect3DDevice7 *This,
    IDirectDrawSurface7 *dst_surface,
    POINT *dst_point,
    IDirectDrawSurface7 *src_surface,
    RECT *src_rect,
    DWORD flags)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    DDSURFACEDESC2 ddesc, sdesc;
    DWORD dfmt, sfmt, bpp;
    DWORD sx, sy, rw, rh, dx, dy;
    HRESULT hr;

    if (dev == NULL || dst_surface == NULL || src_surface == NULL ||
        dst_surface->lpVtbl == NULL || src_surface->lpVtbl == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (flags != 0u) {
        return DDERR_UNSUPPORTED;
    }

    zero_bytes(&ddesc, (DWORD)sizeof(ddesc));
    ddesc.dwSize = (DWORD)sizeof(ddesc);
    hr = IDirectDrawSurface7_GetSurfaceDesc(dst_surface, &ddesc);
    if (FAILED(hr)) return hr;

    zero_bytes(&sdesc, (DWORD)sizeof(sdesc));
    sdesc.dwSize = (DWORD)sizeof(sdesc);
    hr = IDirectDrawSurface7_GetSurfaceDesc(src_surface, &sdesc);
    if (FAILED(hr)) return hr;

    if ((ddesc.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) !=
            (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) ||
        (sdesc.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT)) !=
            (DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT) ||
        ddesc.dwWidth == 0u || ddesc.dwHeight == 0u ||
        sdesc.dwWidth == 0u || sdesc.dwHeight == 0u) {
        return DDERR_INVALIDPARAMS;
    }

    dfmt = classify_tex_pixel_format(&ddesc.ddpfPixelFormat);
    sfmt = classify_tex_pixel_format(&sdesc.ddpfPixelFormat);
    if (dfmt == G9D3D_TEXFMT_NONE || sfmt == G9D3D_TEXFMT_NONE || dfmt != sfmt) {
        return D3DERR_WRONGTEXTUREFORMAT;
    }
    bpp = tex_fmt_bpp(dfmt);

    if (src_rect != NULL) {
        if (src_rect->left < 0 || src_rect->top < 0 ||
            src_rect->right <= src_rect->left || src_rect->bottom <= src_rect->top ||
            (DWORD)src_rect->right > sdesc.dwWidth ||
            (DWORD)src_rect->bottom > sdesc.dwHeight) {
            return DDERR_INVALIDPARAMS;
        }
        sx = (DWORD)src_rect->left;
        sy = (DWORD)src_rect->top;
        rw = (DWORD)(src_rect->right - src_rect->left);
        rh = (DWORD)(src_rect->bottom - src_rect->top);
    } else {
        sx = 0u;
        sy = 0u;
        rw = sdesc.dwWidth;
        rh = sdesc.dwHeight;
    }

    if (dst_point != NULL) {
        if (dst_point->x < 0 || dst_point->y < 0) {
            return DDERR_INVALIDPARAMS;
        }
        dx = (DWORD)dst_point->x;
        dy = (DWORD)dst_point->y;
    } else {
        dx = 0u;
        dy = 0u;
    }

    if (dx > ddesc.dwWidth || dy > ddesc.dwHeight ||
        rw > ddesc.dwWidth - dx || rh > ddesc.dwHeight - dy) {
        return DDERR_INVALIDPARAMS;
    }

    hr = copy_surface_rect_raw(dst_surface, dx, dy, src_surface, sx, sy, rw, rh, bpp);
    if (FAILED(hr)) return hr;

    /* Copy attached mipmap sublevels on full-surface same-size Load. */
    if (dst_point == NULL && src_rect == NULL &&
        ddesc.dwWidth == sdesc.dwWidth && ddesc.dwHeight == sdesc.dwHeight &&
        (ddesc.dwFlags & DDSD_CAPS) != 0u && (sdesc.dwFlags & DDSD_CAPS) != 0u &&
        (ddesc.ddsCaps.dwCaps & DDSCAPS_MIPMAP) != 0u &&
        (sdesc.ddsCaps.dwCaps & DDSCAPS_MIPMAP) != 0u) {
        IDirectDrawSurface7 *dc = dst_surface;
        IDirectDrawSurface7 *sc = src_surface;
        IDirectDrawSurface7 *seen_d[G9D3D_MAX_MIP_LEVELS];
        IDirectDrawSurface7 *seen_s[G9D3D_MAX_MIP_LEVELS];
        DWORD d_mips = ((ddesc.dwFlags & DDSD_MIPMAPCOUNT) != 0u) ? ddesc.dwMipMapCount : 2u;
        DWORD s_mips = ((sdesc.dwFlags & DDSD_MIPMAPCOUNT) != 0u) ? sdesc.dwMipMapCount : 2u;
        DWORD lvl = 1u;
        seen_d[0] = dst_surface;
        seen_s[0] = src_surface;
        while (lvl < G9D3D_MAX_MIP_LEVELS) {
            IDirectDrawSurface7 *dn = NULL;
            IDirectDrawSurface7 *sn = NULL;
            DDSURFACEDESC2 dd2, sd2;
            HRESULT hrd = query_next_mipmap(dc, lvl, d_mips, &dn);
            HRESULT hrs = query_next_mipmap(sc, lvl, s_mips, &sn);
            DWORD k;
            int cyclic = 0;
            if (hrd == DDERR_NOTFOUND || hrs == DDERR_NOTFOUND) {
                if (dn != NULL) IDirectDrawSurface7_Release(dn);
                if (sn != NULL) IDirectDrawSurface7_Release(sn);
                break;
            }
            if (FAILED(hrd) || FAILED(hrs) || dn == NULL || sn == NULL) {
                if (dn != NULL) IDirectDrawSurface7_Release(dn);
                if (sn != NULL) IDirectDrawSurface7_Release(sn);
                if (dc != dst_surface) IDirectDrawSurface7_Release(dc);
                if (sc != src_surface) IDirectDrawSurface7_Release(sc);
                return FAILED(hrd) ? hrd : hrs;
            }
            for (k = 0u; k < lvl; ++k) {
                if (seen_d[k] == dn || seen_s[k] == sn) {
                    cyclic = 1;
                    break;
                }
            }
            zero_bytes(&dd2, (DWORD)sizeof(dd2)); dd2.dwSize = (DWORD)sizeof(dd2);
            zero_bytes(&sd2, (DWORD)sizeof(sd2)); sd2.dwSize = (DWORD)sizeof(sd2);
            if (cyclic ||
                FAILED(IDirectDrawSurface7_GetSurfaceDesc(dn, &dd2)) ||
                FAILED(IDirectDrawSurface7_GetSurfaceDesc(sn, &sd2)) ||
                dd2.dwWidth != sd2.dwWidth || dd2.dwHeight != sd2.dwHeight ||
                dd2.dwWidth == 0u || dd2.dwHeight == 0u ||
                classify_tex_pixel_format(&dd2.ddpfPixelFormat) != dfmt ||
                classify_tex_pixel_format(&sd2.ddpfPixelFormat) != dfmt) {
                IDirectDrawSurface7_Release(dn);
                IDirectDrawSurface7_Release(sn);
                if (dc != dst_surface) IDirectDrawSurface7_Release(dc);
                if (sc != src_surface) IDirectDrawSurface7_Release(sc);
                return DDERR_INVALIDPARAMS;
            }
            hr = copy_surface_rect_raw(dn, 0u, 0u, sn, 0u, 0u,
                                       dd2.dwWidth, dd2.dwHeight, bpp);
            if (dc != dst_surface) IDirectDrawSurface7_Release(dc);
            if (sc != src_surface) IDirectDrawSurface7_Release(sc);
            dc = dn;
            sc = sn;
            seen_d[lvl] = dn;
            seen_s[lvl] = sn;
            if (FAILED(hr)) {
                IDirectDrawSurface7_Release(dc);
                IDirectDrawSurface7_Release(sc);
                return hr;
            }
            ++lvl;
        }
        if (dc != dst_surface) IDirectDrawSurface7_Release(dc);
        if (sc != src_surface) IDirectDrawSurface7_Release(sc);
    }

    if (dev->tex0 != NULL) {
        DWORD k;
        for (k = 0u; k < dev->tex0_levels; ++k) {
            if (dev->tex0_mip_ptrs[k] == (const void *)dst_surface) {
                return apply_texture(dev, dev->tex0);
            }
        }
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_ComputeSphereVisibility(
    IDirect3DDevice7 *This,
    D3DVECTOR *centers,
    D3DVALUE *radii,
    DWORD sphere_count,
    DWORD flags,
    DWORD *ret)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    double planes[6][4];
    double plane_len[6];
    static const DWORD union_bits[6] = {
        D3DSTATUS_CLIPUNIONLEFT, D3DSTATUS_CLIPUNIONRIGHT,
        D3DSTATUS_CLIPUNIONBOTTOM, D3DSTATUS_CLIPUNIONTOP,
        D3DSTATUS_CLIPUNIONFRONT, D3DSTATUS_CLIPUNIONBACK
    };
    static const DWORD inter_bits[6] = {
        D3DSTATUS_CLIPINTERSECTIONLEFT, D3DSTATUS_CLIPINTERSECTIONRIGHT,
        D3DSTATUS_CLIPINTERSECTIONBOTTOM, D3DSTATUS_CLIPINTERSECTIONTOP,
        D3DSTATUS_CLIPINTERSECTIONFRONT, D3DSTATUS_CLIPINTERSECTIONBACK
    };
    static const DWORD gen_union[6] = {
        D3DSTATUS_CLIPUNIONGEN0, D3DSTATUS_CLIPUNIONGEN1,
        D3DSTATUS_CLIPUNIONGEN2, D3DSTATUS_CLIPUNIONGEN3,
        D3DSTATUS_CLIPUNIONGEN4, D3DSTATUS_CLIPUNIONGEN5
    };
    static const DWORD gen_inter[6] = {
        D3DSTATUS_CLIPINTERSECTIONGEN0, D3DSTATUS_CLIPINTERSECTIONGEN1,
        D3DSTATUS_CLIPINTERSECTIONGEN2, D3DSTATUS_CLIPINTERSECTIONGEN3,
        D3DSTATUS_CLIPINTERSECTIONGEN4, D3DSTATUS_CLIPINTERSECTIONGEN5
    };
    const D3DMATRIX *m;
    DWORD i, p;

    if (dev == NULL || centers == NULL || radii == NULL || ret == NULL ||
        sphere_count == 0u || flags != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (!ensure_wvp(dev)) {
        return D3DERR_INVALIDMATRIX;
    }
    for (i = 0u; i < sphere_count; ++i) {
        if (!g9d3d_float_is_finite(centers[i].x) ||
            !g9d3d_float_is_finite(centers[i].y) ||
            !g9d3d_float_is_finite(centers[i].z) ||
            !g9d3d_float_is_finite(radii[i]) ||
            radii[i] < 0.0f) {
            return DDERR_INVALIDPARAMS;
        }
    }

    m = &dev->mat_wvp;
    /* Left: x + w >= 0 */
    planes[0][0] = (double)m->_14 + (double)m->_11;
    planes[0][1] = (double)m->_24 + (double)m->_21;
    planes[0][2] = (double)m->_34 + (double)m->_31;
    planes[0][3] = (double)m->_44 + (double)m->_41;
    /* Right: w - x >= 0 */
    planes[1][0] = (double)m->_14 - (double)m->_11;
    planes[1][1] = (double)m->_24 - (double)m->_21;
    planes[1][2] = (double)m->_34 - (double)m->_31;
    planes[1][3] = (double)m->_44 - (double)m->_41;
    /* Bottom: y + w >= 0 */
    planes[2][0] = (double)m->_14 + (double)m->_12;
    planes[2][1] = (double)m->_24 + (double)m->_22;
    planes[2][2] = (double)m->_34 + (double)m->_32;
    planes[2][3] = (double)m->_44 + (double)m->_42;
    /* Top: w - y >= 0 */
    planes[3][0] = (double)m->_14 - (double)m->_12;
    planes[3][1] = (double)m->_24 - (double)m->_22;
    planes[3][2] = (double)m->_34 - (double)m->_32;
    planes[3][3] = (double)m->_44 - (double)m->_42;
    /* Front: z >= 0 */
    planes[4][0] = (double)m->_13;
    planes[4][1] = (double)m->_23;
    planes[4][2] = (double)m->_33;
    planes[4][3] = (double)m->_43;
    /* Back: w - z >= 0 */
    planes[5][0] = (double)m->_14 - (double)m->_13;
    planes[5][1] = (double)m->_24 - (double)m->_23;
    planes[5][2] = (double)m->_34 - (double)m->_33;
    planes[5][3] = (double)m->_44 - (double)m->_43;

    for (p = 0u; p < 6u; ++p) {
        double len = g9d3d_sqrt(planes[p][0] * planes[p][0] +
                                planes[p][1] * planes[p][1] +
                                planes[p][2] * planes[p][2]);
        plane_len[p] = len;
        if (len > 0.0) {
            planes[p][0] /= len;
            planes[p][1] /= len;
            planes[p][2] /= len;
            planes[p][3] /= len;
        }
    }

    for (i = 0u; i < sphere_count; ++i) {
        double cx = (double)centers[i].x;
        double cy = (double)centers[i].y;
        double cz = (double)centers[i].z;
        double r = (double)radii[i];
        DWORD res = 0u;

        for (p = 0u; p < 6u; ++p) {
            if (plane_len[p] > 0.0) {
                double dist = planes[p][0] * cx + planes[p][1] * cy +
                              planes[p][2] * cz + planes[p][3];
                if (dist < -r) {
                    res |= union_bits[p] | inter_bits[p];
                } else if (dist < r) {
                    res |= union_bits[p];
                }
            } else if (planes[p][3] < 0.0) {
                res |= union_bits[p] | inter_bits[p];
            }
        }
        if (dev->clip_plane_enable != 0u) {
            const D3DMATRIX *w = &dev->mat_world;
            for (p = 0u; p < G9D3D_MAX_CLIPPLANES; ++p) {
                if ((dev->clip_plane_enable & (1u << p)) != 0u) {
                    const float *up = dev->clip_planes[p];
                    double a = (double)w->_11 * up[0] + (double)w->_12 * up[1] + (double)w->_13 * up[2];
                    double b = (double)w->_21 * up[0] + (double)w->_22 * up[1] + (double)w->_23 * up[2];
                    double c = (double)w->_31 * up[0] + (double)w->_32 * up[1] + (double)w->_33 * up[2];
                    double d = (double)w->_41 * up[0] + (double)w->_42 * up[1] + (double)w->_43 * up[2] + up[3];
                    double len = g9d3d_sqrt(a * a + b * b + c * c);
                    if (len > 0.0) {
                        double dist = (a * cx + b * cy + c * cz + d) / len;
                        if (dist < -r) {
                            res |= gen_union[p] | gen_inter[p];
                        } else if (dist < r) {
                            res |= gen_union[p];
                        }
                    } else if (d < 0.0) {
                        res |= gen_union[p] | gen_inter[p];
                    }
                }
            }
        }
        ret[i] = res;
    }
    return D3D_OK;
}

/* =========================================================================
 * Explicitly unsupported IDirect3DDevice7 methods (exact stdcall signatures)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE dev_GetDirect3D(IDirect3DDevice7 *This, IDirect3D7 **d3d) {
    (void)This;
    if (d3d != NULL) {
        *d3d = NULL;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_SetRenderTarget(
    IDirect3DDevice7 *This,
    IDirectDrawSurface7 *surface,
    DWORD flags)
{
    (void)This; (void)surface; (void)flags;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_GetRenderTarget(
    IDirect3DDevice7 *This,
    IDirectDrawSurface7 **surface)
{
    (void)This;
    if (surface != NULL) {
        *surface = NULL;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_PreLoad(IDirect3DDevice7 *This, IDirectDrawSurface7 *surface) {
    (void)This; (void)surface;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_SetClipStatus(
    IDirect3DDevice7 *This,
    D3DCLIPSTATUS *clip_status)
{
    (void)This; (void)clip_status;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_GetClipStatus(
    IDirect3DDevice7 *This,
    D3DCLIPSTATUS *clip_status)
{
    (void)This; (void)clip_status;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_DrawPrimitiveVB(
    IDirect3DDevice7 *This,
    D3DPRIMITIVETYPE primitive_type,
    struct IDirect3DVertexBuffer7 *vb,
    DWORD start_vertex,
    DWORD vertex_count,
    DWORD flags)
{
    (void)This; (void)primitive_type; (void)vb;
    (void)start_vertex; (void)vertex_count; (void)flags;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_DrawIndexedPrimitiveVB(
    IDirect3DDevice7 *This,
    D3DPRIMITIVETYPE primitive_type,
    struct IDirect3DVertexBuffer7 *vb,
    DWORD start_vertex,
    DWORD vertex_count,
    WORD *indices,
    DWORD index_count,
    DWORD flags)
{
    (void)This; (void)primitive_type; (void)vb;
    (void)start_vertex; (void)vertex_count; (void)indices;
    (void)index_count; (void)flags;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dev_GetInfo(
    IDirect3DDevice7 *This,
    DWORD info_id,
    void *info,
    DWORD info_size)
{
    (void)This; (void)info_id; (void)info; (void)info_size;
    return DDERR_UNSUPPORTED;
}

/* Complete 49-entry Direct3D 7 IDirect3DDevice7 COM vtable. */
static const IDirect3DDevice7Vtbl g_device_vtbl = {
    dev_QueryInterface,
    dev_AddRef,
    dev_Release,
    dev_GetCaps,
    dev_EnumTextureFormats,
    dev_BeginScene,
    dev_EndScene,
    dev_GetDirect3D,
    dev_SetRenderTarget,
    dev_GetRenderTarget,
    dev_Clear,
    dev_SetTransform,
    dev_GetTransform,
    dev_SetViewport,
    dev_MultiplyTransform,
    dev_GetViewport,
    dev_SetMaterial,
    dev_GetMaterial,
    dev_SetLight,
    dev_GetLight,
    dev_SetRenderState,
    dev_GetRenderState,
    dev_BeginStateBlock,
    dev_EndStateBlock,
    dev_PreLoad,
    dev_DrawPrimitive,
    dev_DrawIndexedPrimitive,
    dev_SetClipStatus,
    dev_GetClipStatus,
    dev_DrawPrimitiveStrided,
    dev_DrawIndexedPrimitiveStrided,
    dev_DrawPrimitiveVB,
    dev_DrawIndexedPrimitiveVB,
    dev_ComputeSphereVisibility,
    dev_GetTexture,
    dev_SetTexture,
    dev_GetTextureStageState,
    dev_SetTextureStageState,
    dev_ValidateDevice,
    dev_ApplyStateBlock,
    dev_CaptureStateBlock,
    dev_DeleteStateBlock,
    dev_CreateStateBlock,
    dev_Load,
    dev_LightEnable,
    dev_GetLightEnable,
    dev_SetClipPlane,
    dev_GetClipPlane,
    dev_GetInfo
};

/* =========================================================================
 * Glass9x D3D7 Factory, Present, Readback, and DLL Entry Point
 * ========================================================================= */

HRESULT WINAPI G9D3DCreateDevice7(DWORD width, DWORD height, IDirect3DDevice7 **ppDevice) {
    if (ppDevice == NULL) {
        return E_POINTER;
    }
    *ppDevice = NULL;

    if (width == 0u || height == 0u ||
        width > G9D3D_MAX_WIDTH || height > G9D3D_MAX_HEIGHT) {
        return DDERR_INVALIDPARAMS;
    }
    if (g_device.active != 0u) {
        return D3DERR_INITFAILED;
    }
    if (!g9_begin((unsigned)width, (unsigned)height)) {
        return D3DERR_INITFAILED;
    }

    sb_release_all(0);
    zero_bytes(&g_device, (DWORD)sizeof(g_device));
    g_device.iface.lpVtbl = (IDirect3DDevice7Vtbl *)&g_device_vtbl;
    g_device.refcount = 1;
    g_device.active = 1u;
    g_device.in_scene = 0u;
    g_device.recording_sb = 0u;
    g_device.width = width;
    g_device.height = height;
    g_device.viewport.dwX = 0u;
    g_device.viewport.dwY = 0u;
    g_device.viewport.dwWidth = width;
    g_device.viewport.dwHeight = height;
    g_device.viewport.dvMinZ = 0.0f;
    g_device.viewport.dvMaxZ = 1.0f;
    g9d3d_mat_identity(&g_device.mat_world);
    g9d3d_mat_identity(&g_device.mat_view);
    g9d3d_mat_identity(&g_device.mat_proj);
    g9d3d_mat_identity(&g_device.mat_tex0);
    g9d3d_mat_identity(&g_device.mat_wv);
    g9d3d_mat_identity(&g_device.mat_wvp);
    g_device.wvp_dirty = 0u;
    g_device.cull_mode = D3DCULL_CCW;
    g_device.shade_mode = D3DSHADE_GOURAUD;
    g_device.fill_mode = D3DFILL_SOLID;
    g_device.z_enable = D3DZB_FALSE;
    g_device.z_write_enable = 1u;
    g_device.z_func = (DWORD)D3DCMP_LESSEQUAL;
    g_device.z_bias = 0u;
    g_device.alpha_test = 0u;
    g_device.alpha_ref = 0u;
    g_device.alpha_func = D3DCMP_ALWAYS;
    g_device.alpha_blend_enable = 0u;
    g_device.src_blend = (DWORD)D3DBLEND_ONE;
    g_device.dest_blend = (DWORD)D3DBLEND_ZERO;
    g_device.perspective = 1u;
    g_device.fog_start = 0.0f;
    g_device.fog_end = 1.0f;
    g_device.fog_density = 1.0f;
    g_device.range_fog = 0u;
    g_device.texture_factor = 0xFFFFFFFFu;
    g_device.clipping = 1u;
    g_device.clip_plane_enable = 0u;
    g_device.lighting = 1u;
    g_device.color_vertex = 1u;
    g_device.diffuse_source = D3DMCS_COLOR1;
    g_device.material.diffuse.r = g_device.material.diffuse.g = 1.0f;
    g_device.material.diffuse.b = g_device.material.diffuse.a = 1.0f;
    g_device.material.ambient = g_device.material.diffuse;
    g_device.tex0 = NULL;
    g_device.tex0_w = 0u;
    g_device.tex0_h = 0u;
    g_device.tex0_has_alpha = 0u;
    g_device.tex0_bank = 0u;
    g_device.tex0_levels = 0u;
    g_device.tex0_gpu_level = 0u;
    g_device.tss_colorop = (DWORD)D3DTOP_MODULATE;
    g_device.tss_colorarg1 = D3DTA_TEXTURE;
    g_device.tss_colorarg2 = D3DTA_CURRENT;
    g_device.tss_alphaop = (DWORD)D3DTOP_SELECTARG1;
    g_device.tss_alphaarg1 = D3DTA_TEXTURE;
    g_device.tss_alphaarg2 = D3DTA_CURRENT;
    g_device.tss_texcoord_index = 0u;
    g_device.tss_address_u = (DWORD)D3DTADDRESS_WRAP;
    g_device.tss_address_v = (DWORD)D3DTADDRESS_WRAP;
    g_device.tss_magfilter = (DWORD)D3DTFG_POINT;
    g_device.tss_minfilter = (DWORD)D3DTFN_POINT;
    g_device.tss_mipfilter = (DWORD)D3DTFP_NONE;
    g_device.tss_max_mip_level = 0u;
    g_device.tss_mip_lod_bias = 0.0f;
    g_device.tss_tex_transform = (DWORD)D3DTTFF_DISABLE;

    *ppDevice = &g_device.iface;
    return D3D_OK;
}

HRESULT WINAPI G9D3DPresent(IDirect3DDevice7 *pDevice, HDC hdc, INT x, INT y) {
    G9D3DDevice7 *dev = device_from_iface(pDevice);

    if (dev == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (dev->in_scene != 0u) {
        return D3DERR_SCENE_IN_SCENE;
    }
    if (!g9_present((void *)hdc, (int)x, (int)y)) {
        return DDERR_GENERIC;
    }
    return D3D_OK;
}

HRESULT WINAPI G9D3DReadPixel(
    IDirect3DDevice7 *pDevice,
    DWORD x,
    DWORD y,
    D3DCOLOR *pColor)
{
    G9D3DDevice7 *dev = device_from_iface(pDevice);
    unsigned argb = 0u;

    if (pColor == NULL) {
        return E_POINTER;
    }
    if (dev == NULL || x >= dev->width || y >= dev->height) {
        return DDERR_INVALIDPARAMS;
    }
    if (dev->in_scene != 0u) {
        return D3DERR_SCENE_IN_SCENE;
    }
    if (!g9_read((unsigned)x, (unsigned)y, &argb)) {
        return DDERR_GENERIC;
    }
    *pColor = (D3DCOLOR)argb;
    return D3D_OK;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_data_anchor ^= 1u;
        DisableThreadLibraryCalls(hinst);
    } else if (reason == DLL_PROCESS_DETACH) {
        /* Only call G9XGPU.DLL on explicit FreeLibrary (reserved == NULL).
         * Do not invoke external COM Release under the OS loader lock. */
        if (reserved == NULL && g_device.active != 0u) {
            sb_release_all(0);
            g_device.tex0 = NULL;
            g_device.in_scene = 0u;
            g_device.recording_sb = 0u;
            g_device.active = 0u;
            g_device.refcount = 0;
            g9_end();
        }
    }
    return TRUE;
}
