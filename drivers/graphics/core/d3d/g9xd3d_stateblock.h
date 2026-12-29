/* Direct3D 7 state blocks (Begin/End/Create/Apply/Capture/DeleteStateBlock).
 * Pure freestanding C99, static .bss pool (no heap or extra Win32 imports). */
#ifndef G9D3D_STATEBLOCK_H
#define G9D3D_STATEBLOCK_H

#define G9D3D_MAX_STATEBLOCKS 16u

enum {
    SB_RS_CULLMODE        = (1u << 0),
    SB_RS_SHADEMODE       = (1u << 1),
    SB_RS_FILLMODE        = (1u << 2),
    SB_RS_ZENABLE         = (1u << 3),
    SB_RS_ZWRITEENABLE    = (1u << 4),
    SB_RS_ZFUNC           = (1u << 5),
    SB_RS_ZBIAS           = (1u << 6),
    SB_RS_ALPHATEST       = (1u << 7),
    SB_RS_ALPHAREF        = (1u << 8),
    SB_RS_ALPHAFUNC       = (1u << 9),
    SB_RS_ALPHABLEND      = (1u << 10),
    SB_RS_SRCBLEND        = (1u << 11),
    SB_RS_DESTBLEND       = (1u << 12),
    SB_RS_CLIPPING        = (1u << 13),
    SB_RS_LIGHTING        = (1u << 14),
    SB_RS_AMBIENT         = (1u << 15),
    SB_RS_NORMALIZE       = (1u << 16),
    SB_RS_COLORVERTEX     = (1u << 17),
    SB_RS_DIFFUSE_SRC     = (1u << 18),
    SB_RS_AMBIENT_SRC     = (1u << 19),
    SB_RS_EMISSIVE_SRC    = (1u << 20),
    SB_RS_PERSPECTIVE     = (1u << 21),
    SB_RS_FOGENABLE       = (1u << 22),
    SB_RS_FOGCOLOR        = (1u << 23),
    SB_RS_FOGVERTEXMODE   = (1u << 24),
    SB_RS_FOGSTART        = (1u << 25),
    SB_RS_FOGEND          = (1u << 26),
    SB_RS_FOGDENSITY      = (1u << 27),
    SB_RS_RANGEFOG        = (1u << 28),
    SB_RS_TEXTUREFACTOR   = (1u << 29),
    SB_RS_CLIPPLANEENABLE = (1u << 30)
};

#define SB_RS_ALL 0x7FFFFFFFu

#define SB_RS_PIXEL ( \
    SB_RS_SHADEMODE | SB_RS_FILLMODE | \
    SB_RS_ZENABLE | SB_RS_ZWRITEENABLE | SB_RS_ZFUNC | SB_RS_ZBIAS | \
    SB_RS_ALPHATEST | SB_RS_ALPHAREF | SB_RS_ALPHAFUNC | \
    SB_RS_ALPHABLEND | SB_RS_SRCBLEND | SB_RS_DESTBLEND | \
    SB_RS_PERSPECTIVE | SB_RS_FOGENABLE | SB_RS_FOGCOLOR | \
    SB_RS_FOGSTART | SB_RS_FOGEND | SB_RS_FOGDENSITY | \
    SB_RS_TEXTUREFACTOR)

#define SB_RS_VERTEX ( \
    SB_RS_CULLMODE | SB_RS_SHADEMODE | SB_RS_CLIPPING | \
    SB_RS_LIGHTING | SB_RS_AMBIENT | SB_RS_NORMALIZE | SB_RS_COLORVERTEX | \
    SB_RS_DIFFUSE_SRC | SB_RS_AMBIENT_SRC | SB_RS_EMISSIVE_SRC | \
    SB_RS_FOGENABLE | SB_RS_FOGVERTEXMODE | SB_RS_FOGSTART | \
    SB_RS_FOGEND | SB_RS_FOGDENSITY | SB_RS_RANGEFOG | SB_RS_CLIPPLANEENABLE)

enum {
    SB_TSS_COLOROP       = (1u << 0),
    SB_TSS_COLORARG1     = (1u << 1),
    SB_TSS_COLORARG2     = (1u << 2),
    SB_TSS_ALPHAOP       = (1u << 3),
    SB_TSS_ALPHAARG1     = (1u << 4),
    SB_TSS_ALPHAARG2     = (1u << 5),
    SB_TSS_TEXCOORDINDEX = (1u << 6),
    SB_TSS_ADDRESSU      = (1u << 7),
    SB_TSS_ADDRESSV      = (1u << 8),
    SB_TSS_MAGFILTER     = (1u << 9),
    SB_TSS_MINFILTER     = (1u << 10),
    SB_TSS_MIPFILTER     = (1u << 11),
    SB_TSS_MAXMIPLEVEL   = (1u << 12),
    SB_TSS_MIPMAPLODBIAS = (1u << 13),
    SB_TSS_TEXXFORM      = (1u << 14)
};

#define SB_TSS_ALL 0x7FFFu

#define SB_TSS_PIXEL ( \
    SB_TSS_COLOROP | SB_TSS_COLORARG1 | SB_TSS_COLORARG2 | \
    SB_TSS_ALPHAOP | SB_TSS_ALPHAARG1 | SB_TSS_ALPHAARG2 | \
    SB_TSS_ADDRESSU | SB_TSS_ADDRESSV | \
    SB_TSS_MAGFILTER | SB_TSS_MINFILTER | SB_TSS_MIPFILTER | \
    SB_TSS_MAXMIPLEVEL | SB_TSS_MIPMAPLODBIAS)

#define SB_TSS_VERTEX (SB_TSS_TEXCOORDINDEX | SB_TSS_TEXXFORM)

enum {
    SB_XF_WORLD = (1u << 0),
    SB_XF_VIEW  = (1u << 1),
    SB_XF_PROJ  = (1u << 2),
    SB_XF_TEX0  = (1u << 3)
};

typedef struct G9D3DStateBlock {
    DWORD used;
    DWORD rs_mask;
    DWORD tss_mask;
    DWORD xform_mask;
    DWORD has_viewport;
    DWORD has_material;
    DWORD has_tex0;
    DWORD light_mask;
    DWORD light_en_mask;
    DWORD light_en_val;
    DWORD clip_plane_mask;

    DWORD cull_mode;
    DWORD shade_mode;
    DWORD fill_mode;
    DWORD z_enable;
    DWORD z_write_enable;
    DWORD z_func;
    DWORD z_bias;
    DWORD alpha_test;
    DWORD alpha_ref;
    DWORD alpha_func;
    DWORD alpha_blend_enable;
    DWORD src_blend;
    DWORD dest_blend;
    DWORD clipping;
    DWORD lighting;
    DWORD ambient;
    DWORD normalize;
    DWORD color_vertex;
    DWORD diffuse_source;
    DWORD ambient_source;
    DWORD emissive_source;
    DWORD perspective;
    DWORD fog_enable;
    DWORD fog_color;
    DWORD fog_mode;
    float fog_start;
    float fog_end;
    float fog_density;
    DWORD range_fog;
    DWORD texture_factor;
    DWORD clip_plane_enable;

    DWORD tss_colorop;
    DWORD tss_colorarg1;
    DWORD tss_colorarg2;
    DWORD tss_alphaop;
    DWORD tss_alphaarg1;
    DWORD tss_alphaarg2;
    DWORD tss_texcoord_index;
    DWORD tss_address_u;
    DWORD tss_address_v;
    DWORD tss_magfilter;
    DWORD tss_minfilter;
    DWORD tss_mipfilter;
    DWORD tss_max_mip_level;
    float tss_mip_lod_bias;
    DWORD tss_tex_transform;

    IDirectDrawSurface7 *tex0;
    D3DMATRIX mat_world;
    D3DMATRIX mat_view;
    D3DMATRIX mat_proj;
    D3DMATRIX mat_tex0;
    D3DVIEWPORT7 viewport;
    D3DMATERIAL7 material;
    D3DLIGHT7 lights[G9D3D_LIGHT_SLOTS];
    float clip_planes[G9D3D_MAX_CLIPPLANES][4];
} G9D3DStateBlock;

static G9D3DStateBlock g_stateblocks[G9D3D_MAX_STATEBLOCKS];
static G9D3DStateBlock g_sb_rec;

static HRESULT apply_texture(G9D3DDevice7 *dev, IDirectDrawSurface7 *surface);
static HRESULT apply_transform(G9D3DDevice7 *dev, D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m);
static HRESULT apply_viewport(G9D3DDevice7 *dev, const D3DVIEWPORT7 *vp);

static void sb_set_tex0(G9D3DStateBlock *sb, IDirectDrawSurface7 *tex) {
    IDirectDrawSurface7 *old_tex = sb->tex0;
    if (tex != NULL) {
        IDirectDrawSurface7_AddRef(tex);
    }
    sb->tex0 = tex;
    sb->has_tex0 = 1u;
    if (old_tex != NULL) {
        IDirectDrawSurface7_Release(old_tex);
    }
}

static void sb_clear_slot(G9D3DStateBlock *sb, int release_com) {
    IDirectDrawSurface7 *tex = sb->tex0;
    sb->tex0 = NULL;
    zero_bytes(sb, (DWORD)sizeof(*sb));
    if (release_com && tex != NULL) {
        IDirectDrawSurface7_Release(tex);
    }
}

static void sb_release_all(int release_com) {
    DWORD i;
    sb_clear_slot(&g_sb_rec, release_com);
    for (i = 0u; i < G9D3D_MAX_STATEBLOCKS; ++i) {
        sb_clear_slot(&g_stateblocks[i], release_com);
    }
}

static G9D3DStateBlock *sb_lookup(DWORD handle) {
    if (handle == 0u || handle > G9D3D_MAX_STATEBLOCKS) {
        return NULL;
    }
    if (g_stateblocks[handle - 1u].used == 0u) {
        return NULL;
    }
    return &g_stateblocks[handle - 1u];
}

static int sb_record_material(G9D3DDevice7 *dev, const D3DMATERIAL7 *m) {
    if (dev->recording_sb == 0u) return 0;
    g_sb_rec.material = *m;
    g_sb_rec.has_material = 1u;
    return 1;
}

static int sb_record_light(G9D3DDevice7 *dev, DWORD index, const D3DLIGHT7 *light) {
    if (dev->recording_sb == 0u) return 0;
    g_sb_rec.lights[index] = *light;
    g_sb_rec.light_mask |= (1u << index);
    return 1;
}

static int sb_record_light_enable(G9D3DDevice7 *dev, DWORD index, WINBOOL enable) {
    DWORD bit;
    if (dev->recording_sb == 0u) return 0;
    bit = 1u << index;
    g_sb_rec.light_en_mask |= bit;
    if (enable) g_sb_rec.light_en_val |= bit;
    else g_sb_rec.light_en_val &= ~bit;
    return 1;
}

static int sb_record_transform(G9D3DDevice7 *dev, D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m) {
    if (dev->recording_sb == 0u) return 0;
    switch (state) {
    case D3DTRANSFORMSTATE_WORLD:
        g9d3d_mat_copy(&g_sb_rec.mat_world, m);
        g_sb_rec.xform_mask |= SB_XF_WORLD;
        return 1;
    case D3DTRANSFORMSTATE_VIEW:
        g9d3d_mat_copy(&g_sb_rec.mat_view, m);
        g_sb_rec.xform_mask |= SB_XF_VIEW;
        return 1;
    case D3DTRANSFORMSTATE_PROJECTION:
        g9d3d_mat_copy(&g_sb_rec.mat_proj, m);
        g_sb_rec.xform_mask |= SB_XF_PROJ;
        return 1;
    case D3DTRANSFORMSTATE_TEXTURE0:
        g9d3d_mat_copy(&g_sb_rec.mat_tex0, m);
        g_sb_rec.xform_mask |= SB_XF_TEX0;
        return 1;
    default:
        return 0;
    }
}

static int sb_record_viewport(G9D3DDevice7 *dev, const D3DVIEWPORT7 *vp) {
    if (dev->recording_sb == 0u) return 0;
    g_sb_rec.viewport = *vp;
    g_sb_rec.has_viewport = 1u;
    return 1;
}

static int sb_record_clip_plane(G9D3DDevice7 *dev, DWORD idx, const float eq[4]) {
    DWORD k;
    if (dev->recording_sb == 0u) return 0;
    for (k = 0u; k < 4u; ++k) {
        g_sb_rec.clip_planes[idx][k] = eq[k];
    }
    g_sb_rec.clip_plane_mask |= (1u << idx);
    return 1;
}

static void sb_capture_into(const G9D3DDevice7 *dev, G9D3DStateBlock *sb) {
    DWORD m = sb->rs_mask;
    DWORD t = sb->tss_mask;
    DWORD i;

    if (m & SB_RS_CULLMODE)        sb->cull_mode = dev->cull_mode;
    if (m & SB_RS_SHADEMODE)       sb->shade_mode = dev->shade_mode;
    if (m & SB_RS_FILLMODE)        sb->fill_mode = dev->fill_mode;
    if (m & SB_RS_ZENABLE)         sb->z_enable = dev->z_enable;
    if (m & SB_RS_ZWRITEENABLE)    sb->z_write_enable = dev->z_write_enable;
    if (m & SB_RS_ZFUNC)           sb->z_func = dev->z_func;
    if (m & SB_RS_ZBIAS)           sb->z_bias = dev->z_bias;
    if (m & SB_RS_ALPHATEST)       sb->alpha_test = dev->alpha_test;
    if (m & SB_RS_ALPHAREF)        sb->alpha_ref = dev->alpha_ref;
    if (m & SB_RS_ALPHAFUNC)       sb->alpha_func = dev->alpha_func;
    if (m & SB_RS_ALPHABLEND)      sb->alpha_blend_enable = dev->alpha_blend_enable;
    if (m & SB_RS_SRCBLEND)        sb->src_blend = dev->src_blend;
    if (m & SB_RS_DESTBLEND)       sb->dest_blend = dev->dest_blend;
    if (m & SB_RS_CLIPPING)        sb->clipping = dev->clipping;
    if (m & SB_RS_LIGHTING)        sb->lighting = dev->lighting;
    if (m & SB_RS_AMBIENT)         sb->ambient = dev->ambient;
    if (m & SB_RS_NORMALIZE)       sb->normalize = dev->normalize;
    if (m & SB_RS_COLORVERTEX)     sb->color_vertex = dev->color_vertex;
    if (m & SB_RS_DIFFUSE_SRC)     sb->diffuse_source = dev->diffuse_source;
    if (m & SB_RS_AMBIENT_SRC)     sb->ambient_source = dev->ambient_source;
    if (m & SB_RS_EMISSIVE_SRC)    sb->emissive_source = dev->emissive_source;
    if (m & SB_RS_PERSPECTIVE)     sb->perspective = dev->perspective;
    if (m & SB_RS_FOGENABLE)       sb->fog_enable = dev->fog_enable;
    if (m & SB_RS_FOGCOLOR)        sb->fog_color = dev->fog_color;
    if (m & SB_RS_FOGVERTEXMODE)   sb->fog_mode = dev->fog_mode;
    if (m & SB_RS_FOGSTART)        sb->fog_start = dev->fog_start;
    if (m & SB_RS_FOGEND)          sb->fog_end = dev->fog_end;
    if (m & SB_RS_FOGDENSITY)      sb->fog_density = dev->fog_density;
    if (m & SB_RS_RANGEFOG)        sb->range_fog = dev->range_fog;
    if (m & SB_RS_TEXTUREFACTOR)   sb->texture_factor = dev->texture_factor;
    if (m & SB_RS_CLIPPLANEENABLE) sb->clip_plane_enable = dev->clip_plane_enable;

    if (t & SB_TSS_COLOROP)       sb->tss_colorop = dev->tss_colorop;
    if (t & SB_TSS_COLORARG1)     sb->tss_colorarg1 = dev->tss_colorarg1;
    if (t & SB_TSS_COLORARG2)     sb->tss_colorarg2 = dev->tss_colorarg2;
    if (t & SB_TSS_ALPHAOP)       sb->tss_alphaop = dev->tss_alphaop;
    if (t & SB_TSS_ALPHAARG1)     sb->tss_alphaarg1 = dev->tss_alphaarg1;
    if (t & SB_TSS_ALPHAARG2)     sb->tss_alphaarg2 = dev->tss_alphaarg2;
    if (t & SB_TSS_TEXCOORDINDEX) sb->tss_texcoord_index = dev->tss_texcoord_index;
    if (t & SB_TSS_ADDRESSU)      sb->tss_address_u = dev->tss_address_u;
    if (t & SB_TSS_ADDRESSV)      sb->tss_address_v = dev->tss_address_v;
    if (t & SB_TSS_MAGFILTER)     sb->tss_magfilter = dev->tss_magfilter;
    if (t & SB_TSS_MINFILTER)     sb->tss_minfilter = dev->tss_minfilter;
    if (t & SB_TSS_MIPFILTER)     sb->tss_mipfilter = dev->tss_mipfilter;
    if (t & SB_TSS_MAXMIPLEVEL)   sb->tss_max_mip_level = dev->tss_max_mip_level;
    if (t & SB_TSS_MIPMAPLODBIAS) sb->tss_mip_lod_bias = dev->tss_mip_lod_bias;
    if (t & SB_TSS_TEXXFORM)      sb->tss_tex_transform = dev->tss_tex_transform;

    if (sb->xform_mask & SB_XF_WORLD) g9d3d_mat_copy(&sb->mat_world, &dev->mat_world);
    if (sb->xform_mask & SB_XF_VIEW)  g9d3d_mat_copy(&sb->mat_view, &dev->mat_view);
    if (sb->xform_mask & SB_XF_PROJ)  g9d3d_mat_copy(&sb->mat_proj, &dev->mat_proj);
    if (sb->xform_mask & SB_XF_TEX0)  g9d3d_mat_copy(&sb->mat_tex0, &dev->mat_tex0);
    if (sb->has_viewport)             sb->viewport = dev->viewport;
    if (sb->has_material)             sb->material = dev->material;
    if (sb->has_tex0)                 sb_set_tex0(sb, dev->tex0);

    for (i = 0u; i < G9D3D_LIGHT_SLOTS; ++i) {
        DWORD bit = 1u << i;
        if ((sb->light_mask & bit) != 0u && (dev->defined & bit) != 0u) {
            sb->lights[i] = dev->lights[i];
        }
        if ((sb->light_en_mask & bit) != 0u) {
            if ((dev->enabled & bit) != 0u) sb->light_en_val |= bit;
            else sb->light_en_val &= ~bit;
        }
    }
    for (i = 0u; i < G9D3D_MAX_CLIPPLANES; ++i) {
        if ((sb->clip_plane_mask & (1u << i)) != 0u) {
            DWORD k;
            for (k = 0u; k < 4u; ++k) {
                sb->clip_planes[i][k] = dev->clip_planes[i][k];
            }
        }
    }
}

static HRESULT STDMETHODCALLTYPE dev_BeginStateBlock(IDirect3DDevice7 *This) {
    G9D3DDevice7 *dev = device_from_iface(This);
    if (dev == NULL) return DDERR_INVALIDPARAMS;
    if (dev->recording_sb != 0u) return D3DERR_INBEGINSTATEBLOCK;
    sb_clear_slot(&g_sb_rec, 1);
    dev->recording_sb = 1u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_EndStateBlock(IDirect3DDevice7 *This, LPDWORD handle) {
    G9D3DDevice7 *dev = device_from_iface(This);
    DWORD i;
    if (handle != NULL) *handle = 0u;
    if (dev == NULL || handle == NULL) return DDERR_INVALIDPARAMS;
    if (dev->recording_sb == 0u) return D3DERR_NOTINBEGINSTATEBLOCK;

    dev->recording_sb = 0u;
    for (i = 0u; i < G9D3D_MAX_STATEBLOCKS; ++i) {
        if (g_stateblocks[i].used == 0u) {
            copy_bytes(&g_stateblocks[i], &g_sb_rec, (DWORD)sizeof(G9D3DStateBlock));
            g_stateblocks[i].used = 1u;
            /* Ownership of tex0 reference transferred to g_stateblocks[i]. */
            g_sb_rec.tex0 = NULL;
            zero_bytes(&g_sb_rec, (DWORD)sizeof(g_sb_rec));
            *handle = i + 1u;
            return D3D_OK;
        }
    }
    sb_clear_slot(&g_sb_rec, 1);
    return DDERR_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE dev_CreateStateBlock(
    IDirect3DDevice7 *This,
    D3DSTATEBLOCKTYPE type,
    LPDWORD handle)
{
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DStateBlock *sb = NULL;
    DWORD i;
    DWORD slot = 0u;

    if (handle != NULL) *handle = 0u;
    if (dev == NULL || handle == NULL) return DDERR_INVALIDPARAMS;
    if (dev->recording_sb != 0u) return D3DERR_INBEGINSTATEBLOCK;
    if (type != D3DSBT_ALL && type != D3DSBT_PIXELSTATE && type != D3DSBT_VERTEXSTATE) {
        return DDERR_INVALIDPARAMS;
    }

    for (i = 0u; i < G9D3D_MAX_STATEBLOCKS; ++i) {
        if (g_stateblocks[i].used == 0u) {
            sb = &g_stateblocks[i];
            slot = i + 1u;
            break;
        }
    }
    if (sb == NULL) return DDERR_OUTOFMEMORY;

    zero_bytes(sb, (DWORD)sizeof(*sb));
    sb->used = 1u;
    if (type == D3DSBT_ALL) {
        sb->rs_mask = SB_RS_ALL;
        sb->tss_mask = SB_TSS_ALL;
        sb->xform_mask = SB_XF_WORLD | SB_XF_VIEW | SB_XF_PROJ | SB_XF_TEX0;
        sb->has_viewport = 1u;
        sb->has_material = 1u;
        sb->has_tex0 = 1u;
        sb->light_mask = dev->defined;
        sb->light_en_mask = dev->defined;
        sb->clip_plane_mask = (1u << G9D3D_MAX_CLIPPLANES) - 1u;
    } else if (type == D3DSBT_PIXELSTATE) {
        sb->rs_mask = SB_RS_PIXEL;
        sb->tss_mask = SB_TSS_PIXEL;
    } else {
        sb->rs_mask = SB_RS_VERTEX;
        sb->tss_mask = SB_TSS_VERTEX;
        sb->light_mask = dev->defined;
        sb->light_en_mask = dev->defined;
    }
    sb_capture_into(dev, sb);
    *handle = slot;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_ApplyStateBlock(IDirect3DDevice7 *This, DWORD handle) {
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DStateBlock *sb;
    DWORD m, t, i;
    HRESULT hr;

    if (dev == NULL) return DDERR_INVALIDPARAMS;
    if (dev->recording_sb != 0u) return D3DERR_INBEGINSTATEBLOCK;
    sb = sb_lookup(handle);
    if (sb == NULL) return D3DERR_INVALIDSTATEBLOCK;

    m = sb->rs_mask;
    t = sb->tss_mask;

    if (m & SB_RS_CULLMODE)        dev->cull_mode = sb->cull_mode;
    if (m & SB_RS_SHADEMODE)       dev->shade_mode = sb->shade_mode;
    if (m & SB_RS_FILLMODE)        dev->fill_mode = sb->fill_mode;
    if (m & SB_RS_ZENABLE)         dev->z_enable = sb->z_enable;
    if (m & SB_RS_ZWRITEENABLE)    dev->z_write_enable = sb->z_write_enable;
    if (m & SB_RS_ZFUNC)           dev->z_func = sb->z_func;
    if (m & SB_RS_ZBIAS)           dev->z_bias = sb->z_bias;
    if (m & SB_RS_ALPHATEST)       dev->alpha_test = sb->alpha_test;
    if (m & SB_RS_ALPHAREF)        dev->alpha_ref = sb->alpha_ref;
    if (m & SB_RS_ALPHAFUNC)       dev->alpha_func = sb->alpha_func;
    if (m & SB_RS_ALPHABLEND)      dev->alpha_blend_enable = sb->alpha_blend_enable;
    if (m & SB_RS_SRCBLEND)        dev->src_blend = sb->src_blend;
    if (m & SB_RS_DESTBLEND)       dev->dest_blend = sb->dest_blend;
    if (m & SB_RS_CLIPPING)        dev->clipping = sb->clipping;
    if (m & SB_RS_LIGHTING)        dev->lighting = sb->lighting;
    if (m & SB_RS_AMBIENT)         dev->ambient = sb->ambient;
    if (m & SB_RS_NORMALIZE)       dev->normalize = sb->normalize;
    if (m & SB_RS_COLORVERTEX)     dev->color_vertex = sb->color_vertex;
    if (m & SB_RS_DIFFUSE_SRC)     dev->diffuse_source = sb->diffuse_source;
    if (m & SB_RS_AMBIENT_SRC)     dev->ambient_source = sb->ambient_source;
    if (m & SB_RS_EMISSIVE_SRC)    dev->emissive_source = sb->emissive_source;
    if (m & SB_RS_PERSPECTIVE)     dev->perspective = sb->perspective;
    if (m & SB_RS_FOGENABLE)       dev->fog_enable = sb->fog_enable;
    if (m & SB_RS_FOGCOLOR)        dev->fog_color = sb->fog_color;
    if (m & SB_RS_FOGVERTEXMODE)   dev->fog_mode = sb->fog_mode;
    if (m & SB_RS_FOGSTART)        dev->fog_start = sb->fog_start;
    if (m & SB_RS_FOGEND)          dev->fog_end = sb->fog_end;
    if (m & SB_RS_FOGDENSITY)      dev->fog_density = sb->fog_density;
    if (m & SB_RS_RANGEFOG)        dev->range_fog = sb->range_fog;
    if (m & SB_RS_TEXTUREFACTOR)   dev->texture_factor = sb->texture_factor;
    if (m & SB_RS_CLIPPLANEENABLE) dev->clip_plane_enable = sb->clip_plane_enable;

    if (t & SB_TSS_COLOROP)       dev->tss_colorop = sb->tss_colorop;
    if (t & SB_TSS_COLORARG1)     dev->tss_colorarg1 = sb->tss_colorarg1;
    if (t & SB_TSS_COLORARG2)     dev->tss_colorarg2 = sb->tss_colorarg2;
    if (t & SB_TSS_ALPHAOP)       dev->tss_alphaop = sb->tss_alphaop;
    if (t & SB_TSS_ALPHAARG1)     dev->tss_alphaarg1 = sb->tss_alphaarg1;
    if (t & SB_TSS_ALPHAARG2)     dev->tss_alphaarg2 = sb->tss_alphaarg2;
    if (t & SB_TSS_TEXCOORDINDEX) dev->tss_texcoord_index = sb->tss_texcoord_index;
    if (t & SB_TSS_ADDRESSU)      dev->tss_address_u = sb->tss_address_u;
    if (t & SB_TSS_ADDRESSV)      dev->tss_address_v = sb->tss_address_v;
    if (t & SB_TSS_MAGFILTER)     dev->tss_magfilter = sb->tss_magfilter;
    if (t & SB_TSS_MINFILTER)     dev->tss_minfilter = sb->tss_minfilter;
    if (t & SB_TSS_MIPFILTER)     dev->tss_mipfilter = sb->tss_mipfilter;
    if (t & SB_TSS_MAXMIPLEVEL)   dev->tss_max_mip_level = sb->tss_max_mip_level;
    if (t & SB_TSS_MIPMAPLODBIAS) dev->tss_mip_lod_bias = sb->tss_mip_lod_bias;
    if (t & SB_TSS_TEXXFORM)      dev->tss_tex_transform = sb->tss_tex_transform;

    if (sb->xform_mask & SB_XF_WORLD) (void)apply_transform(dev, D3DTRANSFORMSTATE_WORLD, &sb->mat_world);
    if (sb->xform_mask & SB_XF_VIEW)  (void)apply_transform(dev, D3DTRANSFORMSTATE_VIEW, &sb->mat_view);
    if (sb->xform_mask & SB_XF_PROJ)  (void)apply_transform(dev, D3DTRANSFORMSTATE_PROJECTION, &sb->mat_proj);
    if (sb->xform_mask & SB_XF_TEX0)  (void)apply_transform(dev, D3DTRANSFORMSTATE_TEXTURE0, &sb->mat_tex0);
    if (sb->has_viewport)             (void)apply_viewport(dev, &sb->viewport);
    if (sb->has_material)             (void)apply_material(dev, &sb->material);

    for (i = 0u; i < G9D3D_LIGHT_SLOTS; ++i) {
        if ((sb->light_mask & (1u << i)) != 0u) {
            (void)apply_light(dev, i, &sb->lights[i]);
        }
    }
    /* Disable lights before enabling so swapping 8 active lights never trips cap. */
    for (i = 0u; i < G9D3D_LIGHT_SLOTS; ++i) {
        DWORD bit = 1u << i;
        if ((sb->light_en_mask & bit) != 0u && (sb->light_en_val & bit) == 0u) {
            (void)apply_light_enable(dev, i, FALSE);
        }
    }
    for (i = 0u; i < G9D3D_LIGHT_SLOTS; ++i) {
        DWORD bit = 1u << i;
        if ((sb->light_en_mask & bit) != 0u && (sb->light_en_val & bit) != 0u) {
            hr = apply_light_enable(dev, i, TRUE);
            if (FAILED(hr)) return hr;
        }
    }
    for (i = 0u; i < G9D3D_MAX_CLIPPLANES; ++i) {
        if ((sb->clip_plane_mask & (1u << i)) != 0u) {
            DWORD k;
            for (k = 0u; k < 4u; ++k) {
                dev->clip_planes[i][k] = sb->clip_planes[i][k];
            }
        }
    }
    if (sb->has_tex0) {
        hr = apply_texture(dev, sb->tex0);
        if (FAILED(hr)) return hr;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_CaptureStateBlock(IDirect3DDevice7 *This, DWORD handle) {
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DStateBlock *sb;

    if (dev == NULL) return DDERR_INVALIDPARAMS;
    if (dev->recording_sb != 0u) return D3DERR_INBEGINSTATEBLOCK;
    sb = sb_lookup(handle);
    if (sb == NULL) return D3DERR_INVALIDSTATEBLOCK;
    sb_capture_into(dev, sb);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE dev_DeleteStateBlock(IDirect3DDevice7 *This, DWORD handle) {
    G9D3DDevice7 *dev = device_from_iface(This);
    G9D3DStateBlock *sb;

    if (dev == NULL) return DDERR_INVALIDPARAMS;
    if (dev->recording_sb != 0u) return D3DERR_INBEGINSTATEBLOCK;
    sb = sb_lookup(handle);
    if (sb == NULL) return D3DERR_INVALIDSTATEBLOCK;
    sb_clear_slot(sb, 1);
    return D3D_OK;
}

#endif /* G9D3D_STATEBLOCK_H */
