/* Internal plain-C bridge between D3D8 frontend (d3d8.c) and embedded
 * local D3D7 fixed-function core (d3d7_core.c / ../graphics/core/d3d/g9xd3d.c).
 *
 * Intentionally includes neither <d3d.h> nor <d3d8.h> so both translation
 * units compile cleanly without conflicting Direct3D type definitions.
 */
#ifndef GLASSXP_D3D7_BRIDGE_H
#define GLASSXP_D3D7_BRIDGE_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#include <windows.h>

#define GXP_D3D8_MAX_WIDTH      640u
#define GXP_D3D8_MAX_HEIGHT     480u
#define GXP_D3D8_MAX_TEX_DIM    256u
#define GXP_D3D8_MAX_MIP_LEVELS 9u
#define GXP_D3D8_MAX_VERTICES   65535u
#define GXP_D3D8_MAX_PRIMS      65535u
#define GXP_D3D8_MAX_INDICES    196605u
#define GXP_D3D8_MAX_LIGHTS     8u
#define GXP_D3D8_MAX_CLIPPLANES 6u
#define GXP_D3D8_MAX_STATEBLOCKS 16u

enum {
    GXP_D3D8_PS_NONE     = 0u,
    GXP_D3D8_PS_DIFFUSE  = 1u,
    GXP_D3D8_PS_TEXTURE  = 2u,
    GXP_D3D8_PS_MODULATE = 3u
};

enum {
    GXP_D3D8_FMT_NONE     = 0u,
    GXP_D3D8_FMT_A8R8G8B8 = 1u,
    GXP_D3D8_FMT_X8R8G8B8 = 2u,
    GXP_D3D8_FMT_R5G6B5   = 3u,
    GXP_D3D8_FMT_A1R5G5B5 = 4u,
    GXP_D3D8_FMT_X1R5G5B5 = 5u,
    GXP_D3D8_FMT_A4R4G4B4 = 6u
};

typedef struct GxpD3d8TexLevel {
    DWORD width;
    DWORD height;
    DWORD pitch;
    void *bits;
} GxpD3d8TexLevel;

typedef void (*GxpD3d8RefCallback)(void *ctx);

/* Direct3D 8 HRESULTs used across the bridge boundary. */
#define GXP_D3D8_OK                         ((HRESULT)0x00000000L)
#define GXP_D3D8_ERR_NOTAVAILABLE           ((HRESULT)0x8876086AL)
#define GXP_D3D8_ERR_INVALIDCALL            ((HRESULT)0x8876086CL)
#define GXP_D3D8_ERR_OUTOFVIDEOMEMORY       ((HRESULT)0x8876017CL)
#define GXP_D3D8_ERR_UNSUPPORTEDTEXFILTER   ((HRESULT)0x88760822L)

BOOL gxp_d3d7_dllmain(HINSTANCE hinst, DWORD reason, LPVOID reserved);

HRESULT gxp_d3d7_create(DWORD width, DWORD height, int auto_z, void **out_dev);
void gxp_d3d7_destroy(void *dev);

HRESULT gxp_d3d7_begin_scene(void *dev);
HRESULT gxp_d3d7_end_scene(void *dev);
HRESULT gxp_d3d7_clear(void *dev, DWORD count, const void *rects16,
                       DWORD flags, DWORD color, float z, DWORD stencil);

HRESULT gxp_d3d7_set_viewport(void *dev, const void *vp24);
HRESULT gxp_d3d7_get_viewport(void *dev, void *vp24);

HRESULT gxp_d3d7_set_transform(void *dev, DWORD d3d8_state, const void *mat64);
HRESULT gxp_d3d7_get_transform(void *dev, DWORD d3d8_state, void *mat64);
HRESULT gxp_d3d7_mul_transform(void *dev, DWORD d3d8_state, const void *mat64);

HRESULT gxp_d3d7_set_material(void *dev, const void *mat68);
HRESULT gxp_d3d7_get_material(void *dev, void *mat68);

HRESULT gxp_d3d7_set_light(void *dev, DWORD index, const void *light104);
HRESULT gxp_d3d7_get_light(void *dev, DWORD index, void *light104);
HRESULT gxp_d3d7_light_enable(void *dev, DWORD index, BOOL enable);
HRESULT gxp_d3d7_get_light_enable(void *dev, DWORD index, BOOL *enable);

HRESULT gxp_d3d7_set_clip_plane(void *dev, DWORD index, const float plane[4]);
HRESULT gxp_d3d7_get_clip_plane(void *dev, DWORD index, float plane[4]);

HRESULT gxp_d3d7_set_render_state(void *dev, DWORD d3d8_rs, DWORD value);
HRESULT gxp_d3d7_get_render_state(void *dev, DWORD d3d8_rs, DWORD *value);

HRESULT gxp_d3d7_set_tss(void *dev, DWORD stage, DWORD d3d8_tss, DWORD value);
HRESULT gxp_d3d7_get_tss(void *dev, DWORD stage, DWORD d3d8_tss, DWORD *value);

void *gxp_d3d7_tex_create(DWORD fmt_id, DWORD level_count,
                          const GxpD3d8TexLevel *levels,
                          void *owner_ctx,
                          GxpD3d8RefCallback on_addref,
                          GxpD3d8RefCallback on_release);
void gxp_d3d7_tex_release(void *tex_adapter);
HRESULT gxp_d3d7_set_texture(void *dev, void *tex_adapter);
void *gxp_d3d7_get_texture_owner(void *dev);

HRESULT gxp_d3d7_validate_device(void *dev, DWORD ps_mode, DWORD *passes);

int gxp_d3d7_decode_fvf(DWORD d3d8_fvf, DWORD *out_stride);
HRESULT gxp_d3d7_draw_prim(void *dev, DWORD prim_type, DWORD fvf,
                           DWORD ps_mode, const void *verts, DWORD vcount);
HRESULT gxp_d3d7_draw_indexed_prim(void *dev, DWORD prim_type, DWORD fvf,
                                   DWORD ps_mode, const void *verts, DWORD vcount,
                                   const WORD *indices, DWORD icount);

HRESULT gxp_d3d7_present(void *dev, HDC hdc, INT x, INT y);
HRESULT gxp_d3d7_read_pixel(void *dev, DWORD x, DWORD y, DWORD *argb);
int gxp_d3d7_blit_rect(DWORD x, DWORD y, DWORD w, DWORD h,
                       const DWORD *argb_src, DWORD pitch_pixels);

HRESULT gxp_d3d7_begin_sb(void *dev);
HRESULT gxp_d3d7_end_sb(void *dev, DWORD *token);
HRESULT gxp_d3d7_apply_sb(void *dev, DWORD token);
HRESULT gxp_d3d7_capture_sb(void *dev, DWORD token);
HRESULT gxp_d3d7_delete_sb(void *dev, DWORD token);
HRESULT gxp_d3d7_create_sb(void *dev, DWORD type, DWORD *token);

#endif /* GLASSXP_D3D7_BRIDGE_H */
