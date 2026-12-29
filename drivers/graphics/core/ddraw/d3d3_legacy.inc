/*
 * d3d3_legacy.inc - Bounded real Direct3D 3 (DirectX 6.x) COM layer for
 * Glass9x DDRAW.DLL, mapping onto the existing G9DDD3DDevice7 / G9XD3D.DLL
 * pipeline with strict ABI, ownership lifetimes, and fail-closed stubs.
 *
 * Implements:
 *   - IDirect3DTexture2     (6 slots, embedded in G9DDSurface7 for textures)
 *   - IDirect3DLight        (6 slots, live-tracked object)
 *   - IDirect3DMaterial3    (6 slots, live-tracked object)
 *   - IDirect3DViewport3    (21 slots, live-tracked object)
 *   - IDirect3DVertexBuffer (8 slots, CPU-backed FVF buffer)
 *   - IDirect3DDevice3      (42 slots, embedded in G9DDD3DDevice7)
 *   - IDirect3D3            (12 slots, embedded in G9DirectDraw7)
 */

struct G9D3DLight {
    IDirect3DLight iface;
    DWORD magic;
    volatile LONG refcount;
    G9DirectDraw7 *dd;
    D3DLIGHT2 data;
    DWORD has_data;
    G9D3DViewport3 *vp; /* weak back-pointer while attached to a viewport */
    G9D3DLight *next;
};

struct G9D3DMaterial3 {
    IDirect3DMaterial3 iface;
    DWORD magic;
    volatile LONG refcount;
    G9DirectDraw7 *dd;
    D3DMATERIAL data;
    D3DMATERIALHANDLE handle;
    G9D3DMaterial3 *next;
};

struct G9D3DViewport3 {
    IDirect3DViewport3 iface;
    DWORD magic;
    volatile LONG refcount;
    G9DirectDraw7 *dd;
    G9DDD3DDevice7 *dev; /* weak back-pointer while attached to a device */
    D3DVIEWPORT2 vp2;
    DWORD has_vp;
    D3DMATERIALHANDLE bg_mat;
    DWORD has_bg;
    G9D3DLight *lights[G9DD_MAX_VP_LIGHTS]; /* strong refs */
    DWORD light_count;
    G9D3DViewport3 *next;
};

struct G9D3DVertexBuffer {
    IDirect3DVertexBuffer iface;
    DWORD magic;
    volatile LONG refcount;
    G9DirectDraw7 *dd;
    DWORD caps;
    DWORD fvf;
    DWORD num_vertices;
    DWORD stride;
    DWORD byte_size;
    DWORD locked;
    DWORD optimized;
    BYTE *data;
    G9D3DVertexBuffer *next;
};

static const IDirect3DLightVtbl g_d3dlight_vtbl;
static const IDirect3DMaterial3Vtbl g_d3dmat3_vtbl;
static const IDirect3DViewport3Vtbl g_d3dvp3_vtbl;
static const IDirect3DVertexBufferVtbl g_d3dvb_vtbl;

/* =========================================================================
 * Live-object list helpers for D3D3 companion objects
 * ========================================================================= */

static G9DirectDraw7 *dd_from_d3d3(IDirect3D3 *iface) {
    G9DirectDraw7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_dds; cur != NULL; cur = cur->next) {
        if (&cur->d3d3_iface == iface && cur->magic == G9DD_MAGIC_DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static G9DDD3DDevice7 *d3ddev_from_d3d3(IDirect3DDevice3 *iface) {
    G9DDD3DDevice7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_d3ddevs; cur != NULL; cur = cur->next) {
        if (&cur->d3d3_iface == iface && cur->magic == G9DD_MAGIC_D3DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static G9DDSurface7 *tex2_owner(IDirect3DTexture2 *view) {
    G9DDSurface7 *cur;
    if (view == NULL) {
        return NULL;
    }
    for (cur = g_live_surfaces; cur != NULL; cur = cur->next) {
        if (&cur->tex2 == view && cur->magic == G9DD_MAGIC_SURF &&
            cur->refcount > 0 && (cur->caps.dwCaps & DDSCAPS_TEXTURE) != 0u) {
            return cur;
        }
    }
    return NULL;
}

static G9D3DLight *light_from_iface(IDirect3DLight *iface) {
    G9D3DLight *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_lights; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_LGT && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static void list_remove_light(G9D3DLight *l) {
    G9D3DLight **pp = &g_live_lights;
    while (*pp != NULL) {
        if (*pp == l) {
            *pp = l->next;
            l->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static G9D3DMaterial3 *mat3_from_iface(IDirect3DMaterial3 *iface) {
    G9D3DMaterial3 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_mats; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_MAT3 && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static G9D3DMaterial3 *mat3_from_handle(G9DirectDraw7 *dd, D3DMATERIALHANDLE handle) {
    G9D3DMaterial3 *cur;
    if (dd == NULL || handle == 0u) {
        return NULL;
    }
    for (cur = g_live_mats; cur != NULL; cur = cur->next) {
        if (cur->dd == dd && cur->handle == handle &&
            cur->magic == G9DD_MAGIC_MAT3 && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static void list_remove_mat3(G9D3DMaterial3 *m) {
    G9D3DMaterial3 **pp = &g_live_mats;
    while (*pp != NULL) {
        if (*pp == m) {
            *pp = m->next;
            m->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static G9D3DViewport3 *vp3_from_iface(IDirect3DViewport3 *iface) {
    G9D3DViewport3 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_vps; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_VP3 && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static void list_remove_vp3(G9D3DViewport3 *vp) {
    G9D3DViewport3 **pp = &g_live_vps;
    while (*pp != NULL) {
        if (*pp == vp) {
            *pp = vp->next;
            vp->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

static G9D3DVertexBuffer *vb_from_iface(IDirect3DVertexBuffer *iface) {
    G9D3DVertexBuffer *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_vbs; cur != NULL; cur = cur->next) {
        if (&cur->iface == iface && cur->magic == G9DD_MAGIC_VB && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static void list_remove_vb(G9D3DVertexBuffer *vb) {
    G9D3DVertexBuffer **pp = &g_live_vbs;
    while (*pp != NULL) {
        if (*pp == vb) {
            *pp = vb->next;
            vb->next = NULL;
            return;
        }
        pp = &(*pp)->next;
    }
}

/* =========================================================================
 * D3D3 -> D3D7 conversion helpers (caps, materials, lights, viewport, FVF)
 * ========================================================================= */

static DWORD d3d3_fvf_stride(DWORD fvf) {
    DWORD pos = fvf & (DWORD)D3DFVF_POSITION_MASK;
    DWORD tex_count = (fvf & (DWORD)D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    DWORD tex_fmt_bits = fvf >> 16;
    DWORD stride = 0u;

    if ((fvf & (DWORD)(D3DFVF_RESERVED0 | D3DFVF_RESERVED2)) != 0u) {
        return 0u;
    }
    if (pos == (DWORD)D3DFVF_XYZRHW) {
        if ((fvf & (DWORD)(D3DFVF_NORMAL | D3DFVF_RESERVED1)) != 0u) {
            return 0u;
        }
        stride = 16u;
    } else if (pos == (DWORD)D3DFVF_XYZ) {
        if ((fvf & (DWORD)D3DFVF_NORMAL) != 0u &&
            (fvf & (DWORD)D3DFVF_RESERVED1) != 0u) {
            return 0u;
        }
        stride = 12u;
    } else {
        return 0u;
    }
    if (tex_count > 8u || tex_fmt_bits != 0u) {
        return 0u;
    }
    if ((fvf & (DWORD)D3DFVF_NORMAL) != 0u) {
        stride += 12u;
    }
    if ((fvf & (DWORD)D3DFVF_RESERVED1) != 0u) {
        stride += 4u;
    }
    if ((fvf & (DWORD)D3DFVF_DIFFUSE) != 0u) {
        stride += 4u;
    }
    if ((fvf & (DWORD)D3DFVF_SPECULAR) != 0u) {
        stride += 4u;
    }
    stride += tex_count * 8u;
    return stride;
}

static void fill_d3d3_caps_from_7(
    const D3DDEVICEDESC7 *src,
    D3DDEVICEDESC *hal_desc,
    D3DDEVICEDESC *hel_desc)
{
    if (hal_desc != NULL) {
        zero_bytes(hal_desc, (DWORD)sizeof(*hal_desc));
        hal_desc->dwSize = (DWORD)sizeof(D3DDEVICEDESC);
        hal_desc->dwFlags = (DWORD)(D3DDD_COLORMODEL | D3DDD_DEVCAPS |
                                    D3DDD_TRANSFORMCAPS | D3DDD_LIGHTINGCAPS |
                                    D3DDD_BCLIPPING | D3DDD_LINECAPS |
                                    D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH |
                                    D3DDD_DEVICEZBUFFERBITDEPTH | D3DDD_MAXVERTEXCOUNT);
        hal_desc->dcmColorModel = D3DCOLOR_RGB;
        hal_desc->dwDevCaps = src->dwDevCaps;
        hal_desc->dtcTransformCaps.dwSize = (DWORD)sizeof(D3DTRANSFORMCAPS);
        hal_desc->dtcTransformCaps.dwCaps = D3DTRANSFORMCAPS_CLIP;
        hal_desc->bClipping = TRUE;
        hal_desc->dlcLightingCaps.dwSize = (DWORD)sizeof(D3DLIGHTINGCAPS);
        hal_desc->dlcLightingCaps.dwCaps = (DWORD)(D3DLIGHTCAPS_POINT |
                                                   D3DLIGHTCAPS_SPOT |
                                                   D3DLIGHTCAPS_DIRECTIONAL);
        hal_desc->dlcLightingCaps.dwLightingModel = D3DLIGHTINGMODEL_RGB;
        hal_desc->dlcLightingCaps.dwNumLights = src->dwMaxActiveLights;
        copy_bytes(&hal_desc->dpcLineCaps, &src->dpcLineCaps, (DWORD)sizeof(D3DPRIMCAPS));
        copy_bytes(&hal_desc->dpcTriCaps, &src->dpcTriCaps, (DWORD)sizeof(D3DPRIMCAPS));
        hal_desc->dpcLineCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
        hal_desc->dpcTriCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
        hal_desc->dwDeviceRenderBitDepth = src->dwDeviceRenderBitDepth;
        hal_desc->dwDeviceZBufferBitDepth = src->dwDeviceZBufferBitDepth;
        hal_desc->dwMaxBufferSize = 0u;
        hal_desc->dwMaxVertexCount = G9D3D_MAX_VERTICES;
        hal_desc->dwMinTextureWidth = src->dwMinTextureWidth;
        hal_desc->dwMinTextureHeight = src->dwMinTextureHeight;
        hal_desc->dwMaxTextureWidth = src->dwMaxTextureWidth;
        hal_desc->dwMaxTextureHeight = src->dwMaxTextureHeight;
        hal_desc->dwMaxTextureRepeat = src->dwMaxTextureRepeat;
        hal_desc->dwMaxTextureAspectRatio = src->dwMaxTextureAspectRatio;
        hal_desc->dwMaxAnisotropy = src->dwMaxAnisotropy;
        hal_desc->dvGuardBandLeft = src->dvGuardBandLeft;
        hal_desc->dvGuardBandTop = src->dvGuardBandTop;
        hal_desc->dvGuardBandRight = src->dvGuardBandRight;
        hal_desc->dvGuardBandBottom = src->dvGuardBandBottom;
        hal_desc->dvExtentsAdjust = src->dvExtentsAdjust;
        hal_desc->dwStencilCaps = src->dwStencilCaps;
        hal_desc->dwFVFCaps = src->dwFVFCaps;
        hal_desc->dwTextureOpCaps = src->dwTextureOpCaps;
        hal_desc->wMaxTextureBlendStages = src->wMaxTextureBlendStages;
        hal_desc->wMaxSimultaneousTextures = src->wMaxSimultaneousTextures;
    }

    if (hel_desc != NULL) {
        zero_bytes(hel_desc, (DWORD)sizeof(*hel_desc));
        hel_desc->dwSize = (DWORD)sizeof(D3DDEVICEDESC);
        hel_desc->dwFlags = (DWORD)(D3DDD_COLORMODEL | D3DDD_TRANSFORMCAPS |
                                    D3DDD_LIGHTINGCAPS | D3DDD_BCLIPPING);
        hel_desc->dcmColorModel = D3DCOLOR_RGB;
        hel_desc->dtcTransformCaps.dwSize = (DWORD)sizeof(D3DTRANSFORMCAPS);
        hel_desc->dtcTransformCaps.dwCaps = D3DTRANSFORMCAPS_CLIP;
        hel_desc->bClipping = TRUE;
        hel_desc->dlcLightingCaps.dwSize = (DWORD)sizeof(D3DLIGHTINGCAPS);
        hel_desc->dlcLightingCaps.dwCaps = (DWORD)(D3DLIGHTCAPS_POINT |
                                                   D3DLIGHTCAPS_SPOT |
                                                   D3DLIGHTCAPS_DIRECTIONAL);
        hel_desc->dlcLightingCaps.dwLightingModel = D3DLIGHTINGMODEL_RGB;
        hel_desc->dlcLightingCaps.dwNumLights = src->dwMaxActiveLights;
        hel_desc->dpcLineCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
        hel_desc->dpcTriCaps.dwSize = (DWORD)sizeof(D3DPRIMCAPS);
    }
}

static void query_dd_d3d7_hal_caps(G9DirectDraw7 *dd, D3DDEVICEDESC7 *out) {
    if (dd->d3d_caps_cached != 0u) {
        copy_bytes(out, &dd->d3d_caps, (DWORD)sizeof(*out));
    } else if (dd->active_d3d != NULL &&
               SUCCEEDED(IDirect3DDevice7_GetCaps(dd->active_d3d->inner, out))) {
        copy_bytes(&dd->d3d_caps, out, (DWORD)sizeof(*out));
        dd->d3d_caps_cached = 1u;
    } else if (g_gpu_dd == NULL && dd->fn_d3d_create != NULL) {
        IDirect3DDevice7 *probe = NULL;
        if (SUCCEEDED(dd->fn_d3d_create(16u, 16u, &probe)) && probe != NULL) {
            if (SUCCEEDED(IDirect3DDevice7_GetCaps(probe, out))) {
                copy_bytes(&dd->d3d_caps, out, (DWORD)sizeof(*out));
                dd->d3d_caps_cached = 1u;
            } else {
                fill_default_d3d7_hal_caps(out);
            }
            IDirect3DDevice7_Release(probe);
        } else {
            fill_default_d3d7_hal_caps(out);
        }
    } else {
        fill_default_d3d7_hal_caps(out);
    }
    normalize_d3d7_hal_caps(out, &g_iid_idirect3dhal);
}

static void convert_mat_to_7(const D3DMATERIAL *src, D3DMATERIAL7 *dst) {
    zero_bytes(dst, (DWORD)sizeof(*dst));
    copy_bytes(&dst->dcvDiffuse, &src->dcvDiffuse, (DWORD)sizeof(D3DCOLORVALUE));
    copy_bytes(&dst->dcvAmbient, &src->dcvAmbient, (DWORD)sizeof(D3DCOLORVALUE));
    copy_bytes(&dst->dcvSpecular, &src->dcvSpecular, (DWORD)sizeof(D3DCOLORVALUE));
    copy_bytes(&dst->dcvEmissive, &src->dcvEmissive, (DWORD)sizeof(D3DCOLORVALUE));
    dst->dvPower = src->dvPower;
}

static int convert_light2_to_7(const D3DLIGHT2 *src, D3DLIGHT7 *dst) {
    if (src->dltType != D3DLIGHT_POINT &&
        src->dltType != D3DLIGHT_SPOT &&
        src->dltType != D3DLIGHT_DIRECTIONAL) {
        return 0;
    }
    zero_bytes(dst, (DWORD)sizeof(*dst));
    dst->dltType = src->dltType;
    copy_bytes(&dst->dcvDiffuse, &src->dcvColor, (DWORD)sizeof(D3DCOLORVALUE));
    copy_bytes(&dst->dvPosition, &src->dvPosition, (DWORD)sizeof(D3DVECTOR));
    copy_bytes(&dst->dvDirection, &src->dvDirection, (DWORD)sizeof(D3DVECTOR));
    dst->dvRange = src->dvRange;
    dst->dvFalloff = src->dvFalloff;
    dst->dvAttenuation0 = src->dvAttenuation0;
    dst->dvAttenuation1 = src->dvAttenuation1;
    dst->dvAttenuation2 = src->dvAttenuation2;
    dst->dvTheta = src->dvTheta;
    dst->dvPhi = src->dvPhi;
    return 1;
}

static DWORD clamp_color_byte(float f) {
    int v;
    if (f <= 0.0f) return 0u;
    if (f >= 1.0f) return 255u;
    v = (int)(f * 255.0f + 0.5f);
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (DWORD)v;
}

static D3DCOLOR colorvalue_to_d3dcolor(const D3DCOLORVALUE *cv) {
    DWORD a = clamp_color_byte(cv->a);
    DWORD r = clamp_color_byte(cv->r);
    DWORD g = clamp_color_byte(cv->g);
    DWORD b = clamp_color_byte(cv->b);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void d3d3_sync_viewport_lights(G9DDD3DDevice7 *dev) {
    G9D3DViewport3 *vp;
    DWORD i;

    if (dev == NULL || dev->inner == NULL) {
        return;
    }
    vp = dev->current_vp;
    for (i = 0u; i < G9DD_MAX_VP_LIGHTS; ++i) {
        if (vp != NULL && i < vp->light_count &&
            vp->lights[i] != NULL && vp->lights[i]->has_data != 0u) {
            D3DLIGHT7 l7;
            if (convert_light2_to_7(&vp->lights[i]->data, &l7) &&
                SUCCEEDED(IDirect3DDevice7_SetLight(dev->inner, i, &l7))) {
                WINBOOL active = ((vp->lights[i]->data.dwFlags & D3DLIGHT_ACTIVE) != 0u)
                    ? TRUE : FALSE;
                (void)IDirect3DDevice7_LightEnable(dev->inner, i, active);
                continue;
            }
        }
        (void)IDirect3DDevice7_LightEnable(dev->inner, i, FALSE);
    }
}

static HRESULT d3d3_push_viewport(G9DDD3DDevice7 *dev, const G9D3DViewport3 *vp) {
    D3DVIEWPORT7 vp7;
    if (dev == NULL || dev->inner == NULL || vp == NULL || vp->has_vp == 0u) {
        return D3D_OK;
    }
    vp7.dwX = vp->vp2.dwX;
    vp7.dwY = vp->vp2.dwY;
    vp7.dwWidth = vp->vp2.dwWidth;
    vp7.dwHeight = vp->vp2.dwHeight;
    vp7.dvMinZ = vp->vp2.dvMinZ;
    vp7.dvMaxZ = vp->vp2.dvMaxZ;
    return IDirect3DDevice7_SetViewport(dev->inner, &vp7);
}

static void d3d3_detach_all_viewports(G9DDD3DDevice7 *dev) {
    DWORD i;
    if (dev == NULL) {
        return;
    }
    dev->current_vp = NULL;
    for (i = 0u; i < dev->viewport_count; ++i) {
        G9D3DViewport3 *vp = dev->viewports[i];
        dev->viewports[i] = NULL;
        if (vp != NULL) {
            vp->dev = NULL;
            vp->iface.lpVtbl->Release(&vp->iface);
        }
    }
    dev->viewport_count = 0u;
}

/* =========================================================================
 * IDirect3DTexture2 (6 vtable slots, embedded in G9DDSurface7 for textures)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE tex2_QueryInterface(
    IDirect3DTexture2 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DDSurface7 *surf;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    surf = tex2_owner(This);
    if (surf == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    return surf_QueryInterface(&surf->iface, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE tex2_AddRef(IDirect3DTexture2 *This) {
    G9DDSurface7 *surf = tex2_owner(This);
    if (surf == NULL) {
        return 0u;
    }
    return surf_AddRef(&surf->iface);
}

static ULONG STDMETHODCALLTYPE tex2_Release(IDirect3DTexture2 *This) {
    G9DDSurface7 *surf = tex2_owner(This);
    if (surf == NULL) {
        return 0u;
    }
    return surf_Release(&surf->iface);
}

static HRESULT STDMETHODCALLTYPE tex2_GetHandle(
    IDirect3DTexture2 *This,
    struct IDirect3DDevice2 *lpDirect3DDevice2,
    D3DTEXTUREHANDLE *lpHandle)
{
    G9DDSurface7 *surf = tex2_owner(This);
    (void)lpDirect3DDevice2;
    if (lpHandle != NULL) {
        *lpHandle = 0u;
    }
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE tex2_PaletteChanged(
    IDirect3DTexture2 *This,
    DWORD dwStart,
    DWORD dwCount)
{
    G9DDSurface7 *surf = tex2_owner(This);
    (void)dwStart; (void)dwCount;
    if (surf == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static int tex_pf_exact_equal(const DDPIXELFORMAT *a, const DDPIXELFORMAT *b) {
    return (a->dwFlags == b->dwFlags &&
            a->dwRGBBitCount == b->dwRGBBitCount &&
            a->dwRBitMask == b->dwRBitMask &&
            a->dwGBitMask == b->dwGBitMask &&
            a->dwBBitMask == b->dwBBitMask &&
            a->dwRGBAlphaBitMask == b->dwRGBAlphaBitMask) ? 1 : 0;
}

static HRESULT STDMETHODCALLTYPE tex2_Load(
    IDirect3DTexture2 *This,
    IDirect3DTexture2 *lpD3DTexture2)
{
    G9DDSurface7 *dst = tex2_owner(This);
    G9DDSurface7 *src = tex2_owner(lpD3DTexture2);
    G9DDSurface7 *dcur, *scur;

    if (dst == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (src == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (dst->lost != 0u || src->lost != 0u) {
        return DDERR_SURFACELOST;
    }
    if (dst->locked != 0u || src->locked != 0u) {
        return DDERR_SURFACEBUSY;
    }
    if (dst == src) {
        return D3D_OK;
    }
    if (dst->dd != NULL && dst->dd->active_d3d != NULL &&
        dst->dd->active_d3d->inner != NULL) {
        return IDirect3DDevice7_Load(dst->dd->active_d3d->inner,
                                     &dst->iface, NULL, &src->iface, NULL, 0u);
    }

    /* Validate every level before mutating destination (atomic pre-pass). */
    for (dcur = dst, scur = src; dcur != NULL && scur != NULL;
         dcur = dcur->mip_next, scur = scur->mip_next) {
        if (dcur->lost != 0u || scur->lost != 0u) {
            return DDERR_SURFACELOST;
        }
        if (dcur->locked != 0u || scur->locked != 0u) {
            return DDERR_SURFACEBUSY;
        }
        if (dcur->w != scur->w || dcur->h != scur->h ||
            !tex_pf_exact_equal(&dcur->pf, &scur->pf) ||
            dcur->pixels == NULL || scur->pixels == NULL) {
            return DDERR_INVALIDPARAMS;
        }
    }
    for (dcur = dst, scur = src; dcur != NULL && scur != NULL;
         dcur = dcur->mip_next, scur = scur->mip_next) {
        copy_bytes(dcur->pixels, scur->pixels, dcur->w * dcur->h * (DWORD)sizeof(DWORD));
    }
    return D3D_OK;
}

static const IDirect3DTexture2Vtbl g_tex2_vtbl = {
    tex2_QueryInterface,
    tex2_AddRef,
    tex2_Release,
    tex2_GetHandle,
    tex2_PaletteChanged,
    tex2_Load
};

/* =========================================================================
 * IDirect3DLight (6 vtable slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE light_QueryInterface(
    IDirect3DLight *This,
    REFIID riid,
    void **ppvObject)
{
    G9D3DLight *l;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    l = light_from_iface(This);
    if (l == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirect3dlight)) {
        atomic_add_u32(&l->refcount, 1);
        *ppvObject = &l->iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE light_AddRef(IDirect3DLight *This) {
    G9D3DLight *l = light_from_iface(This);
    if (l == NULL) {
        return 0u;
    }
    return atomic_add_u32(&l->refcount, 1);
}

static ULONG STDMETHODCALLTYPE light_Release(IDirect3DLight *This) {
    G9D3DLight *l = light_from_iface(This);
    ULONG remaining;
    if (l == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&l->refcount, -1);
    if (remaining == 0u) {
        G9DirectDraw7 *dd = l->dd;
        list_remove_light(l);
        l->vp = NULL;
        l->magic = 0u;
        GlobalFree(l);
        if (dd != NULL) {
            IDirectDraw7_Release(&dd->iface);
        }
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE light_Initialize(
    IDirect3DLight *This,
    IDirect3D *lpDirect3D)
{
    G9D3DLight *l = light_from_iface(This);
    (void)lpDirect3D;
    if (l == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT STDMETHODCALLTYPE light_SetLight(
    IDirect3DLight *This,
    D3DLIGHT *lpLight)
{
    G9D3DLight *l = light_from_iface(This);
    D3DLIGHT2 tmp;
    D3DLIGHT7 chk;

    if (l == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpLight == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpLight->dwSize != (DWORD)sizeof(D3DLIGHT) &&
        lpLight->dwSize != (DWORD)sizeof(D3DLIGHT2)) {
        return DDERR_INVALIDPARAMS;
    }

    zero_bytes(&tmp, (DWORD)sizeof(tmp));
    copy_bytes(&tmp, lpLight, lpLight->dwSize);
    tmp.dwSize = (DWORD)sizeof(D3DLIGHT2);
    if (lpLight->dwSize == (DWORD)sizeof(D3DLIGHT)) {
        tmp.dwFlags = D3DLIGHT_ACTIVE;
    }
    if (!convert_light2_to_7(&tmp, &chk)) {
        return D3DERR_LIGHT_SET_FAILED;
    }

    copy_bytes(&l->data, &tmp, (DWORD)sizeof(tmp));
    l->has_data = 1u;
    if (l->vp != NULL && l->vp->dev != NULL && l->vp->dev->current_vp == l->vp) {
        d3d3_sync_viewport_lights(l->vp->dev);
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE light_GetLight(
    IDirect3DLight *This,
    D3DLIGHT *lpLight)
{
    G9D3DLight *l = light_from_iface(This);
    DWORD sz;
    if (l == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpLight == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    sz = lpLight->dwSize;
    if (sz != (DWORD)sizeof(D3DLIGHT) && sz != (DWORD)sizeof(D3DLIGHT2)) {
        return DDERR_INVALIDPARAMS;
    }
    copy_bytes(lpLight, &l->data, sz);
    lpLight->dwSize = sz;
    return D3D_OK;
}

static const IDirect3DLightVtbl g_d3dlight_vtbl = {
    light_QueryInterface,
    light_AddRef,
    light_Release,
    light_Initialize,
    light_SetLight,
    light_GetLight
};

/* =========================================================================
 * IDirect3DMaterial3 (6 vtable slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE mat3_QueryInterface(
    IDirect3DMaterial3 *This,
    REFIID riid,
    void **ppvObject)
{
    G9D3DMaterial3 *m;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    m = mat3_from_iface(This);
    if (m == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirect3dmaterial3)) {
        atomic_add_u32(&m->refcount, 1);
        *ppvObject = &m->iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE mat3_AddRef(IDirect3DMaterial3 *This) {
    G9D3DMaterial3 *m = mat3_from_iface(This);
    if (m == NULL) {
        return 0u;
    }
    return atomic_add_u32(&m->refcount, 1);
}

static ULONG STDMETHODCALLTYPE mat3_Release(IDirect3DMaterial3 *This) {
    G9D3DMaterial3 *m = mat3_from_iface(This);
    ULONG remaining;
    if (m == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&m->refcount, -1);
    if (remaining == 0u) {
        G9DirectDraw7 *dd = m->dd;
        if (dd != NULL && dd->active_d3d != NULL &&
            dd->active_d3d->current_mat_handle == m->handle) {
            dd->active_d3d->current_mat_handle = 0u;
        }
        list_remove_mat3(m);
        m->magic = 0u;
        GlobalFree(m);
        if (dd != NULL) {
            IDirectDraw7_Release(&dd->iface);
        }
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE mat3_SetMaterial(
    IDirect3DMaterial3 *This,
    D3DMATERIAL *lpMat)
{
    G9D3DMaterial3 *m = mat3_from_iface(This);
    if (m == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpMat == NULL || lpMat->dwSize != (DWORD)sizeof(D3DMATERIAL)) {
        return DDERR_INVALIDPARAMS;
    }
    copy_bytes(&m->data, lpMat, (DWORD)sizeof(D3DMATERIAL));
    if (m->dd != NULL && m->dd->active_d3d != NULL &&
        m->dd->active_d3d->inner != NULL &&
        m->dd->active_d3d->current_mat_handle == m->handle) {
        D3DMATERIAL7 m7;
        convert_mat_to_7(&m->data, &m7);
        return IDirect3DDevice7_SetMaterial(m->dd->active_d3d->inner, &m7);
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE mat3_GetMaterial(
    IDirect3DMaterial3 *This,
    D3DMATERIAL *lpMat)
{
    G9D3DMaterial3 *m = mat3_from_iface(This);
    if (m == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpMat == NULL || lpMat->dwSize != (DWORD)sizeof(D3DMATERIAL)) {
        return DDERR_INVALIDPARAMS;
    }
    copy_bytes(lpMat, &m->data, (DWORD)sizeof(D3DMATERIAL));
    lpMat->dwSize = (DWORD)sizeof(D3DMATERIAL);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE mat3_GetHandle(
    IDirect3DMaterial3 *This,
    IDirect3DDevice3 *lpDirect3DDevice,
    D3DMATERIALHANDLE *lpHandle)
{
    G9D3DMaterial3 *m = mat3_from_iface(This);
    G9DDD3DDevice7 *dev;
    if (lpHandle != NULL) {
        *lpHandle = 0u;
    }
    if (m == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    dev = d3ddev_from_d3d3(lpDirect3DDevice);
    if (dev == NULL || lpHandle == NULL || dev->dd != m->dd) {
        return DDERR_INVALIDPARAMS;
    }
    *lpHandle = m->handle;
    return D3D_OK;
}

static const IDirect3DMaterial3Vtbl g_d3dmat3_vtbl = {
    mat3_QueryInterface,
    mat3_AddRef,
    mat3_Release,
    mat3_SetMaterial,
    mat3_GetMaterial,
    mat3_GetHandle
};

/* =========================================================================
 * IDirect3DViewport3 (21 vtable slots)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE vp3_QueryInterface(
    IDirect3DViewport3 *This,
    REFIID riid,
    void **ppvObject)
{
    G9D3DViewport3 *vp;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    vp = vp3_from_iface(This);
    if (vp == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirect3dviewport3)) {
        atomic_add_u32(&vp->refcount, 1);
        *ppvObject = &vp->iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE vp3_AddRef(IDirect3DViewport3 *This) {
    G9D3DViewport3 *vp = vp3_from_iface(This);
    if (vp == NULL) {
        return 0u;
    }
    return atomic_add_u32(&vp->refcount, 1);
}

static ULONG STDMETHODCALLTYPE vp3_Release(IDirect3DViewport3 *This) {
    G9D3DViewport3 *vp = vp3_from_iface(This);
    ULONG remaining;
    if (vp == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&vp->refcount, -1);
    if (remaining == 0u) {
        G9DirectDraw7 *dd = vp->dd;
        DWORD i;
        list_remove_vp3(vp);
        for (i = 0u; i < vp->light_count; ++i) {
            G9D3DLight *l = vp->lights[i];
            vp->lights[i] = NULL;
            if (l != NULL) {
                l->vp = NULL;
                l->iface.lpVtbl->Release(&l->iface);
            }
        }
        vp->light_count = 0u;
        vp->dev = NULL;
        vp->magic = 0u;
        GlobalFree(vp);
        if (dd != NULL) {
            IDirectDraw7_Release(&dd->iface);
        }
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE vp3_Initialize(
    IDirect3DViewport3 *This,
    IDirect3D *lpDirect3D)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    (void)lpDirect3D;
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT STDMETHODCALLTYPE vp3_GetViewport(
    IDirect3DViewport3 *This,
    D3DVIEWPORT *lpData)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpData == NULL || lpData->dwSize != (DWORD)sizeof(D3DVIEWPORT)) {
        return DDERR_INVALIDPARAMS;
    }
    zero_bytes(lpData, (DWORD)sizeof(*lpData));
    lpData->dwSize = (DWORD)sizeof(D3DVIEWPORT);
    lpData->dwX = vp->vp2.dwX;
    lpData->dwY = vp->vp2.dwY;
    lpData->dwWidth = vp->vp2.dwWidth;
    lpData->dwHeight = vp->vp2.dwHeight;
    lpData->dvScaleX = (float)vp->vp2.dwWidth * 0.5f;
    lpData->dvScaleY = (float)vp->vp2.dwHeight * 0.5f;
    lpData->dvMaxX = 1.0f;
    lpData->dvMaxY = 1.0f;
    lpData->dvMinZ = vp->vp2.dvMinZ;
    lpData->dvMaxZ = vp->vp2.dvMaxZ;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_SetViewport(
    IDirect3DViewport3 *This,
    D3DVIEWPORT *lpData)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    D3DVIEWPORT2 saved;
    DWORD had_vp;

    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpData == NULL || lpData->dwSize != (DWORD)sizeof(D3DVIEWPORT)) {
        return DDERR_INVALIDPARAMS;
    }
    saved = vp->vp2;
    had_vp = vp->has_vp;

    zero_bytes(&vp->vp2, (DWORD)sizeof(vp->vp2));
    vp->vp2.dwSize = (DWORD)sizeof(D3DVIEWPORT2);
    vp->vp2.dwX = lpData->dwX;
    vp->vp2.dwY = lpData->dwY;
    vp->vp2.dwWidth = lpData->dwWidth;
    vp->vp2.dwHeight = lpData->dwHeight;
    vp->vp2.dvClipX = -1.0f;
    vp->vp2.dvClipY = 1.0f;
    vp->vp2.dvClipWidth = 2.0f;
    vp->vp2.dvClipHeight = 2.0f;
    vp->vp2.dvMinZ = lpData->dvMinZ;
    vp->vp2.dvMaxZ = lpData->dvMaxZ;
    vp->has_vp = 1u;

    if (vp->dev != NULL && vp->dev->current_vp == vp) {
        HRESULT hr = d3d3_push_viewport(vp->dev, vp);
        if (FAILED(hr)) {
            vp->vp2 = saved;
            vp->has_vp = had_vp;
            return hr;
        }
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_TransformVertices(
    IDirect3DViewport3 *This,
    DWORD dwVertexCount,
    D3DTRANSFORMDATA *lpData,
    DWORD dwFlags,
    DWORD *lpOffscreen)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    (void)dwVertexCount; (void)lpData; (void)dwFlags;
    if (lpOffscreen != NULL) {
        *lpOffscreen = 0u;
    }
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE vp3_LightElements(
    IDirect3DViewport3 *This,
    DWORD dwElementCount,
    D3DLIGHTDATA *lpData)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    (void)dwElementCount; (void)lpData;
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE vp3_SetBackground(
    IDirect3DViewport3 *This,
    D3DMATERIALHANDLE hMat)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    vp->bg_mat = hMat;
    vp->has_bg = (hMat != 0u) ? 1u : 0u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_GetBackground(
    IDirect3DViewport3 *This,
    D3DMATERIALHANDLE *lphMat,
    WINBOOL *lpValid)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lphMat == NULL || lpValid == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    *lphMat = vp->bg_mat;
    *lpValid = vp->has_bg ? TRUE : FALSE;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_SetBackgroundDepth(
    IDirect3DViewport3 *This,
    IDirectDrawSurface *lpDDSurface)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    (void)lpDDSurface;
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE vp3_GetBackgroundDepth(
    IDirect3DViewport3 *This,
    IDirectDrawSurface **lplpDDSurface,
    WINBOOL *lpValid)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    if (lplpDDSurface != NULL) *lplpDDSurface = NULL;
    if (lpValid != NULL) *lpValid = FALSE;
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE vp3_Clear(
    IDirect3DViewport3 *This,
    DWORD dwCount,
    D3DRECT *lpRects,
    DWORD dwFlags)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    D3DCOLOR bg = 0xFF000000u;
    int switched_vp = 0;
    HRESULT hr;

    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (vp->dev == NULL) {
        return D3DERR_VIEWPORTHASNODEVICE;
    }
    if (vp->has_bg != 0u) {
        G9D3DMaterial3 *m = mat3_from_handle(vp->dd, vp->bg_mat);
        if (m != NULL) {
            bg = colorvalue_to_d3dcolor(&m->data.dcvDiffuse);
        }
    }
    if (vp->has_vp != 0u && vp->dev->current_vp != vp) {
        hr = d3d3_push_viewport(vp->dev, vp);
        if (FAILED(hr)) {
            return hr;
        }
        switched_vp = 1;
    }
    hr = d3ddev_Clear(&vp->dev->iface, dwCount, lpRects, dwFlags, bg, 1.0f, 0u);
    if (switched_vp && vp->dev->current_vp != NULL) {
        (void)d3d3_push_viewport(vp->dev, vp->dev->current_vp);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE vp3_AddLight(
    IDirect3DViewport3 *This,
    IDirect3DLight *lpLight)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    G9D3DLight *l;

    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    l = light_from_iface(lpLight);
    if (l == NULL || l->dd != vp->dd) {
        return DDERR_INVALIDPARAMS;
    }
    if (l->vp != NULL) {
        return D3DERR_LIGHTHASVIEWPORT;
    }
    if (vp->light_count >= G9DD_MAX_VP_LIGHTS) {
        return DDERR_OUTOFMEMORY;
    }
    atomic_add_u32(&l->refcount, 1);
    l->vp = vp;
    vp->lights[vp->light_count++] = l;
    if (vp->dev != NULL && vp->dev->current_vp == vp) {
        d3d3_sync_viewport_lights(vp->dev);
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_DeleteLight(
    IDirect3DViewport3 *This,
    IDirect3DLight *lpLight)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    G9D3DLight *l;
    DWORD i;

    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    l = light_from_iface(lpLight);
    if (l == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    for (i = 0u; i < vp->light_count; ++i) {
        if (vp->lights[i] == l) {
            DWORD j;
            for (j = i; j + 1u < vp->light_count; ++j) {
                vp->lights[j] = vp->lights[j + 1u];
            }
            vp->lights[--vp->light_count] = NULL;
            l->vp = NULL;
            l->iface.lpVtbl->Release(&l->iface);
            if (vp->dev != NULL && vp->dev->current_vp == vp) {
                d3d3_sync_viewport_lights(vp->dev);
            }
            return D3D_OK;
        }
    }
    return D3DERR_LIGHTNOTINTHISVIEWPORT;
}

static HRESULT STDMETHODCALLTYPE vp3_NextLight(
    IDirect3DViewport3 *This,
    IDirect3DLight *lpLight,
    IDirect3DLight **lplpLight,
    DWORD dwFlags)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    G9D3DLight *found = NULL;
    DWORD i;

    if (lplpLight != NULL) {
        *lplpLight = NULL;
    }
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpLight == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (dwFlags == D3DNEXT_HEAD) {
        if (vp->light_count > 0u) {
            found = vp->lights[0];
        }
    } else if (dwFlags == D3DNEXT_TAIL) {
        if (vp->light_count > 0u) {
            found = vp->lights[vp->light_count - 1u];
        }
    } else if (dwFlags == D3DNEXT_NEXT) {
        G9D3DLight *ref = light_from_iface(lpLight);
        if (ref == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        for (i = 0u; i < vp->light_count; ++i) {
            if (vp->lights[i] == ref) {
                if (i + 1u < vp->light_count) {
                    found = vp->lights[i + 1u];
                }
                break;
            }
        }
        if (i == vp->light_count) {
            return D3DERR_LIGHTNOTINTHISVIEWPORT;
        }
    } else {
        return DDERR_INVALIDPARAMS;
    }

    if (found != NULL) {
        atomic_add_u32(&found->refcount, 1);
        *lplpLight = &found->iface;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_GetViewport2(
    IDirect3DViewport3 *This,
    D3DVIEWPORT2 *lpData)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpData == NULL || lpData->dwSize != (DWORD)sizeof(D3DVIEWPORT2)) {
        return DDERR_INVALIDPARAMS;
    }
    copy_bytes(lpData, &vp->vp2, (DWORD)sizeof(D3DVIEWPORT2));
    lpData->dwSize = (DWORD)sizeof(D3DVIEWPORT2);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_SetViewport2(
    IDirect3DViewport3 *This,
    D3DVIEWPORT2 *lpData)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    D3DVIEWPORT2 saved;
    DWORD had_vp;

    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpData == NULL || lpData->dwSize != (DWORD)sizeof(D3DVIEWPORT2)) {
        return DDERR_INVALIDPARAMS;
    }
    saved = vp->vp2;
    had_vp = vp->has_vp;
    copy_bytes(&vp->vp2, lpData, (DWORD)sizeof(D3DVIEWPORT2));
    vp->vp2.dwSize = (DWORD)sizeof(D3DVIEWPORT2);
    vp->has_vp = 1u;

    if (vp->dev != NULL && vp->dev->current_vp == vp) {
        HRESULT hr = d3d3_push_viewport(vp->dev, vp);
        if (FAILED(hr)) {
            vp->vp2 = saved;
            vp->has_vp = had_vp;
            return hr;
        }
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vp3_SetBackgroundDepth2(
    IDirect3DViewport3 *This,
    IDirectDrawSurface4 *lpDDS)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    (void)lpDDS;
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE vp3_GetBackgroundDepth2(
    IDirect3DViewport3 *This,
    IDirectDrawSurface4 **lplpDDS,
    WINBOOL *lpValid)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    if (lplpDDS != NULL) *lplpDDS = NULL;
    if (lpValid != NULL) *lpValid = FALSE;
    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE vp3_Clear2(
    IDirect3DViewport3 *This,
    DWORD dwCount,
    D3DRECT *lpRects,
    DWORD dwFlags,
    DWORD dwColor,
    D3DVALUE dvZ,
    DWORD dwStencil)
{
    G9D3DViewport3 *vp = vp3_from_iface(This);
    int switched_vp = 0;
    HRESULT hr;

    if (vp == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (vp->dev == NULL) {
        return D3DERR_VIEWPORTHASNODEVICE;
    }
    if (vp->has_vp != 0u && vp->dev->current_vp != vp) {
        hr = d3d3_push_viewport(vp->dev, vp);
        if (FAILED(hr)) {
            return hr;
        }
        switched_vp = 1;
    }
    hr = d3ddev_Clear(&vp->dev->iface, dwCount, lpRects, dwFlags,
                      (D3DCOLOR)dwColor, dvZ, dwStencil);
    if (switched_vp && vp->dev->current_vp != NULL) {
        (void)d3d3_push_viewport(vp->dev, vp->dev->current_vp);
    }
    return hr;
}

static const IDirect3DViewport3Vtbl g_d3dvp3_vtbl = {
    vp3_QueryInterface,
    vp3_AddRef,
    vp3_Release,
    vp3_Initialize,
    vp3_GetViewport,
    vp3_SetViewport,
    vp3_TransformVertices,
    vp3_LightElements,
    vp3_SetBackground,
    vp3_GetBackground,
    vp3_SetBackgroundDepth,
    vp3_GetBackgroundDepth,
    vp3_Clear,
    vp3_AddLight,
    vp3_DeleteLight,
    vp3_NextLight,
    vp3_GetViewport2,
    vp3_SetViewport2,
    vp3_SetBackgroundDepth2,
    vp3_GetBackgroundDepth2,
    vp3_Clear2
};

/* =========================================================================
 * IDirect3DVertexBuffer (8 vtable slots, CPU-backed FVF buffer)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE vb_QueryInterface(
    IDirect3DVertexBuffer *This,
    REFIID riid,
    void **ppvObject)
{
    G9D3DVertexBuffer *vb;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    vb = vb_from_iface(This);
    if (vb == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    if (guid_equal(riid, &g_iid_iunknown) || guid_equal(riid, &g_iid_idirect3dvertexbuffer)) {
        atomic_add_u32(&vb->refcount, 1);
        *ppvObject = &vb->iface;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE vb_AddRef(IDirect3DVertexBuffer *This) {
    G9D3DVertexBuffer *vb = vb_from_iface(This);
    if (vb == NULL) {
        return 0u;
    }
    return atomic_add_u32(&vb->refcount, 1);
}

static ULONG STDMETHODCALLTYPE vb_Release(IDirect3DVertexBuffer *This) {
    G9D3DVertexBuffer *vb = vb_from_iface(This);
    ULONG remaining;
    if (vb == NULL) {
        return 0u;
    }
    remaining = atomic_add_u32(&vb->refcount, -1);
    if (remaining == 0u) {
        G9DirectDraw7 *dd = vb->dd;
        list_remove_vb(vb);
        if (vb->data != NULL) {
            GlobalFree(vb->data);
            vb->data = NULL;
        }
        vb->magic = 0u;
        GlobalFree(vb);
        if (dd != NULL) {
            IDirectDraw7_Release(&dd->iface);
        }
    }
    return remaining;
}

static HRESULT STDMETHODCALLTYPE vb_Lock(
    IDirect3DVertexBuffer *This,
    DWORD dwFlags,
    void **lplpData,
    DWORD *lpdwSize)
{
    const DWORD allowed = (DWORD)(DDLOCK_WAIT | DDLOCK_READONLY | DDLOCK_WRITEONLY |
                                  DDLOCK_NOSYSLOCK | DDLOCK_NOOVERWRITE |
                                  DDLOCK_DISCARDCONTENTS | DDLOCK_DONOTWAIT);
    G9D3DVertexBuffer *vb = vb_from_iface(This);

    if (lplpData != NULL) {
        *lplpData = NULL;
    }
    if (lpdwSize != NULL) {
        *lpdwSize = 0u;
    }
    if (vb == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpData == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & ~allowed) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((dwFlags & DDLOCK_READONLY) != 0u && (dwFlags & DDLOCK_WRITEONLY) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (vb->optimized != 0u) {
        return D3DERR_VERTEXBUFFEROPTIMIZED;
    }
    if (vb->locked != 0u) {
        return D3DERR_VERTEXBUFFERLOCKED;
    }
    vb->locked = 1u;
    *lplpData = vb->data;
    if (lpdwSize != NULL) {
        *lpdwSize = vb->byte_size;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vb_Unlock(IDirect3DVertexBuffer *This) {
    G9D3DVertexBuffer *vb = vb_from_iface(This);
    if (vb == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (vb->locked == 0u) {
        return DDERR_NOTLOCKED;
    }
    vb->locked = 0u;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vb_ProcessVertices(
    IDirect3DVertexBuffer *This,
    DWORD dwVertexOp,
    DWORD dwDestIndex,
    DWORD dwCount,
    IDirect3DVertexBuffer *lpSrcBuffer,
    DWORD dwSrcIndex,
    IDirect3DDevice3 *lpD3DDevice,
    DWORD dwFlags)
{
    G9D3DVertexBuffer *vb = vb_from_iface(This);
    (void)dwVertexOp; (void)dwDestIndex; (void)dwCount;
    (void)lpSrcBuffer; (void)dwSrcIndex; (void)lpD3DDevice; (void)dwFlags;
    if (vb == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE vb_GetVertexBufferDesc(
    IDirect3DVertexBuffer *This,
    D3DVERTEXBUFFERDESC *lpVBDesc)
{
    G9D3DVertexBuffer *vb = vb_from_iface(This);
    if (vb == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpVBDesc == NULL || lpVBDesc->dwSize != (DWORD)sizeof(D3DVERTEXBUFFERDESC)) {
        return DDERR_INVALIDPARAMS;
    }
    lpVBDesc->dwSize = (DWORD)sizeof(D3DVERTEXBUFFERDESC);
    lpVBDesc->dwCaps = vb->caps;
    lpVBDesc->dwFVF = vb->fvf;
    lpVBDesc->dwNumVertices = vb->num_vertices;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE vb_Optimize(
    IDirect3DVertexBuffer *This,
    IDirect3DDevice3 *lpD3DDevice,
    DWORD dwFlags)
{
    G9D3DVertexBuffer *vb = vb_from_iface(This);
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(lpD3DDevice);

    if (vb == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (dev == NULL || dev->dd != vb->dd || dwFlags != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if (vb->locked != 0u) {
        return D3DERR_VERTEXBUFFERLOCKED;
    }
    if (vb->optimized != 0u) {
        return D3DERR_VERTEXBUFFEROPTIMIZED;
    }
    vb->optimized = 1u;
    vb->caps |= (DWORD)D3DVBCAPS_OPTIMIZED;
    return D3D_OK;
}

static const IDirect3DVertexBufferVtbl g_d3dvb_vtbl = {
    vb_QueryInterface,
    vb_AddRef,
    vb_Release,
    vb_Lock,
    vb_Unlock,
    vb_ProcessVertices,
    vb_GetVertexBufferDesc,
    vb_Optimize
};

/* =========================================================================
 * IDirect3DDevice3 (42 vtable slots, embedded in G9DDD3DDevice7)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE d3d3dev_QueryInterface(
    IDirect3DDevice3 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DDD3DDevice7 *dev;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    dev = d3ddev_from_d3d3(This);
    if (dev == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    return d3ddev_QueryInterface(&dev->iface, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE d3d3dev_AddRef(IDirect3DDevice3 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return 0u;
    }
    return d3ddev_AddRef(&dev->iface);
}

static ULONG STDMETHODCALLTYPE d3d3dev_Release(IDirect3DDevice3 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return 0u;
    }
    return d3ddev_Release(&dev->iface);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetCaps(
    IDirect3DDevice3 *This,
    D3DDEVICEDESC *hal_desc,
    D3DDEVICEDESC *hel_desc)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    D3DDEVICEDESC7 desc7;
    HRESULT hr;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (hal_desc == NULL && hel_desc == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (hal_desc != NULL && hal_desc->dwSize != (DWORD)sizeof(D3DDEVICEDESC)) {
        return DDERR_INVALIDPARAMS;
    }
    if (hel_desc != NULL && hel_desc->dwSize != (DWORD)sizeof(D3DDEVICEDESC)) {
        return DDERR_INVALIDPARAMS;
    }

    hr = d3ddev_GetCaps(&dev->iface, &desc7);
    if (FAILED(hr)) {
        return hr;
    }
    fill_d3d3_caps_from_7(&desc7, hal_desc, hel_desc);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetStats(
    IDirect3DDevice3 *This,
    D3DSTATS *stats)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    (void)stats;
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_AddViewport(
    IDirect3DDevice3 *This,
    IDirect3DViewport3 *lpViewport)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9D3DViewport3 *vp;
    DWORD i;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    vp = vp3_from_iface(lpViewport);
    if (vp == NULL || vp->dd != dev->dd) {
        return DDERR_INVALIDPARAMS;
    }
    for (i = 0u; i < dev->viewport_count; ++i) {
        if (dev->viewports[i] == vp) {
            return D3D_OK;
        }
    }
    if (vp->dev != NULL && vp->dev != dev) {
        return DDERR_INVALIDPARAMS;
    }
    if (dev->viewport_count >= G9DD_MAX_VIEWPORTS) {
        return DDERR_OUTOFMEMORY;
    }
    atomic_add_u32(&vp->refcount, 1);
    vp->dev = dev;
    dev->viewports[dev->viewport_count++] = vp;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_DeleteViewport(
    IDirect3DDevice3 *This,
    IDirect3DViewport3 *lpViewport)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9D3DViewport3 *vp;
    DWORD i;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    vp = vp3_from_iface(lpViewport);
    if (vp == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    for (i = 0u; i < dev->viewport_count; ++i) {
        if (dev->viewports[i] == vp) {
            DWORD j;
            if (dev->current_vp == vp) {
                dev->current_vp = NULL;
                d3d3_sync_viewport_lights(dev);
            }
            for (j = i; j + 1u < dev->viewport_count; ++j) {
                dev->viewports[j] = dev->viewports[j + 1u];
            }
            dev->viewports[--dev->viewport_count] = NULL;
            vp->dev = NULL;
            vp->iface.lpVtbl->Release(&vp->iface);
            return D3D_OK;
        }
    }
    return DDERR_INVALIDPARAMS;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_NextViewport(
    IDirect3DDevice3 *This,
    IDirect3DViewport3 *ref,
    IDirect3DViewport3 **viewport,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9D3DViewport3 *found = NULL;
    DWORD i;

    if (viewport != NULL) {
        *viewport = NULL;
    }
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (viewport == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (flags == D3DNEXT_HEAD) {
        if (dev->viewport_count > 0u) {
            found = dev->viewports[0];
        }
    } else if (flags == D3DNEXT_TAIL) {
        if (dev->viewport_count > 0u) {
            found = dev->viewports[dev->viewport_count - 1u];
        }
    } else if (flags == D3DNEXT_NEXT) {
        G9D3DViewport3 *rvp = vp3_from_iface(ref);
        if (rvp == NULL) {
            return DDERR_INVALIDPARAMS;
        }
        for (i = 0u; i < dev->viewport_count; ++i) {
            if (dev->viewports[i] == rvp) {
                if (i + 1u < dev->viewport_count) {
                    found = dev->viewports[i + 1u];
                }
                break;
            }
        }
        if (i == dev->viewport_count) {
            return DDERR_INVALIDPARAMS;
        }
    } else {
        return DDERR_INVALIDPARAMS;
    }

    if (found != NULL) {
        atomic_add_u32(&found->refcount, 1);
        *viewport = &found->iface;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_EnumTextureFormats(
    IDirect3DDevice3 *This,
    LPD3DENUMPIXELFORMATSCALLBACK cb,
    void *ctx)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return d3ddev_EnumTextureFormats(&dev->iface, cb, ctx);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_BeginScene(IDirect3DDevice3 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return d3ddev_BeginScene(&dev->iface);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_EndScene(IDirect3DDevice3 *This) {
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return d3ddev_EndScene(&dev->iface);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetDirect3D(
    IDirect3DDevice3 *This,
    IDirect3D3 **d3d)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (d3d != NULL) {
        *d3d = NULL;
    }
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (d3d == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    atomic_add_u32(&dev->dd->refcount, 1);
    *d3d = &dev->dd->d3d3_iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetCurrentViewport(
    IDirect3DDevice3 *This,
    IDirect3DViewport3 *lpViewport)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9D3DViewport3 *vp;
    DWORD i;
    HRESULT hr;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    vp = vp3_from_iface(lpViewport);
    if (vp == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    for (i = 0u; i < dev->viewport_count; ++i) {
        if (dev->viewports[i] == vp) {
            hr = d3d3_push_viewport(dev, vp);
            if (FAILED(hr)) {
                return hr;
            }
            dev->current_vp = vp;
            d3d3_sync_viewport_lights(dev);
            return D3D_OK;
        }
    }
    return D3DERR_INVALIDCURRENTVIEWPORT;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetCurrentViewport(
    IDirect3DDevice3 *This,
    IDirect3DViewport3 **lplpViewport)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (lplpViewport != NULL) {
        *lplpViewport = NULL;
    }
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpViewport == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (dev->current_vp == NULL) {
        return D3DERR_NOVIEWPORTS;
    }
    atomic_add_u32(&dev->current_vp->refcount, 1);
    *lplpViewport = &dev->current_vp->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetRenderTarget(
    IDirect3DDevice3 *This,
    IDirectDrawSurface4 *surface,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9DDSurface7 *surf;
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    surf = legacy4_owner(surface);
    if (surf == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    return d3ddev_SetRenderTarget(&dev->iface, &surf->iface, flags);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetRenderTarget(
    IDirect3DDevice3 *This,
    IDirectDrawSurface4 **surface)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (surface != NULL) {
        *surface = NULL;
    }
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (surface == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    atomic_add_u32(&dev->target->refcount, 1);
    *surface = &dev->target->v4;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_Begin(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    DWORD fvf,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    (void)pt; (void)fvf; (void)flags;
    return (dev != NULL) ? DDERR_UNSUPPORTED : DDERR_INVALIDOBJECT;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_BeginIndexed(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    DWORD fvf,
    void *verts,
    DWORD count,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    (void)pt; (void)fvf; (void)verts; (void)count; (void)flags;
    return (dev != NULL) ? DDERR_UNSUPPORTED : DDERR_INVALIDOBJECT;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_Vertex(IDirect3DDevice3 *This, void *vertex) {
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    (void)vertex;
    return (dev != NULL) ? DDERR_UNSUPPORTED : DDERR_INVALIDOBJECT;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_Index(IDirect3DDevice3 *This, WORD idx) {
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    (void)idx;
    return (dev != NULL) ? DDERR_UNSUPPORTED : DDERR_INVALIDOBJECT;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_End(IDirect3DDevice3 *This, DWORD flags) {
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    (void)flags;
    return (dev != NULL) ? DDERR_UNSUPPORTED : DDERR_INVALIDOBJECT;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetRenderState(
    IDirect3DDevice3 *This,
    D3DRENDERSTATETYPE state,
    LPDWORD value)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (value == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    switch (state) {
    case D3DRENDERSTATE_TEXTUREHANDLE:
        *value = 0u;
        return D3D_OK;
    case D3DRENDERSTATE_LASTPIXEL:
        *value = 1u;
        return D3D_OK;
    case D3DRENDERSTATE_ZVISIBLE:
    case D3DRENDERSTATE_SUBPIXELX:
    case D3DRENDERSTATE_STIPPLEENABLE:
    case D3DRENDERSTATE_TRANSLUCENTSORTINDEPENDENT:
        *value = 0u;
        return D3D_OK;
    default:
        return d3ddev_GetRenderState(&dev->iface, state, value);
    }
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetRenderState(
    IDirect3DDevice3 *This,
    D3DRENDERSTATETYPE state,
    DWORD value)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    switch (state) {
    case D3DRENDERSTATE_TEXTUREHANDLE:
        return (value == 0u) ? D3D_OK : DDERR_UNSUPPORTED;
    case D3DRENDERSTATE_LASTPIXEL:
        return (value != 0u) ? D3D_OK : DDERR_UNSUPPORTED;
    case D3DRENDERSTATE_ZVISIBLE:
    case D3DRENDERSTATE_SUBPIXELX:
    case D3DRENDERSTATE_STIPPLEENABLE:
    case D3DRENDERSTATE_TRANSLUCENTSORTINDEPENDENT:
        return (value == 0u) ? D3D_OK : DDERR_UNSUPPORTED;
    case D3DRENDERSTATE_FLUSHBATCH:
        return D3D_OK;
    default:
        return d3ddev_SetRenderState(&dev->iface, state, value);
    }
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetLightState(
    IDirect3DDevice3 *This,
    D3DLIGHTSTATETYPE state,
    LPDWORD value)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (value == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    switch (state) {
    case D3DLIGHTSTATE_MATERIAL:
        *value = (DWORD)dev->current_mat_handle;
        return D3D_OK;
    case D3DLIGHTSTATE_AMBIENT:
        return d3ddev_GetRenderState(&dev->iface, D3DRENDERSTATE_AMBIENT, value);
    case D3DLIGHTSTATE_COLORMODEL:
        *value = (DWORD)D3DCOLOR_RGB;
        return D3D_OK;
    case D3DLIGHTSTATE_FOGMODE:
        return d3ddev_GetRenderState(&dev->iface, D3DRENDERSTATE_FOGVERTEXMODE, value);
    case D3DLIGHTSTATE_FOGSTART:
        return d3ddev_GetRenderState(&dev->iface, D3DRENDERSTATE_FOGSTART, value);
    case D3DLIGHTSTATE_FOGEND:
        return d3ddev_GetRenderState(&dev->iface, D3DRENDERSTATE_FOGEND, value);
    case D3DLIGHTSTATE_FOGDENSITY:
        return d3ddev_GetRenderState(&dev->iface, D3DRENDERSTATE_FOGDENSITY, value);
    case D3DLIGHTSTATE_COLORVERTEX:
        return d3ddev_GetRenderState(&dev->iface, D3DRENDERSTATE_COLORVERTEX, value);
    default:
        return DDERR_INVALIDPARAMS;
    }
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetLightState(
    IDirect3DDevice3 *This,
    D3DLIGHTSTATETYPE state,
    DWORD value)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    switch (state) {
    case D3DLIGHTSTATE_MATERIAL: {
        D3DMATERIAL7 m7;
        if (value == 0u) {
            dev->current_mat_handle = 0u;
            zero_bytes(&m7, (DWORD)sizeof(m7));
            return d3ddev_SetMaterial(&dev->iface, &m7);
        }
        {
            G9D3DMaterial3 *m = mat3_from_handle(dev->dd, (D3DMATERIALHANDLE)value);
            HRESULT hr;
            if (m == NULL) {
                return DDERR_INVALIDPARAMS;
            }
            convert_mat_to_7(&m->data, &m7);
            hr = d3ddev_SetMaterial(&dev->iface, &m7);
            if (SUCCEEDED(hr)) {
                dev->current_mat_handle = m->handle;
            }
            return hr;
        }
    }
    case D3DLIGHTSTATE_AMBIENT:
        return d3ddev_SetRenderState(&dev->iface, D3DRENDERSTATE_AMBIENT, value);
    case D3DLIGHTSTATE_COLORMODEL:
        if (value == (DWORD)D3DCOLOR_RGB) {
            return D3D_OK;
        }
        return (value == (DWORD)D3DCOLOR_MONO) ? DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
    case D3DLIGHTSTATE_FOGMODE:
        return d3ddev_SetRenderState(&dev->iface, D3DRENDERSTATE_FOGVERTEXMODE, value);
    case D3DLIGHTSTATE_FOGSTART:
        return d3ddev_SetRenderState(&dev->iface, D3DRENDERSTATE_FOGSTART, value);
    case D3DLIGHTSTATE_FOGEND:
        return d3ddev_SetRenderState(&dev->iface, D3DRENDERSTATE_FOGEND, value);
    case D3DLIGHTSTATE_FOGDENSITY:
        return d3ddev_SetRenderState(&dev->iface, D3DRENDERSTATE_FOGDENSITY, value);
    case D3DLIGHTSTATE_COLORVERTEX:
        return d3ddev_SetRenderState(&dev->iface, D3DRENDERSTATE_COLORVERTEX, value);
    default:
        return DDERR_INVALIDPARAMS;
    }
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetTransform(
    IDirect3DDevice3 *This,
    D3DTRANSFORMSTATETYPE state,
    D3DMATRIX *matrix)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_SetTransform(&dev->iface, state, matrix);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetTransform(
    IDirect3DDevice3 *This,
    D3DTRANSFORMSTATETYPE state,
    D3DMATRIX *matrix)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_GetTransform(&dev->iface, state, matrix);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_MultiplyTransform(
    IDirect3DDevice3 *This,
    D3DTRANSFORMSTATETYPE state,
    D3DMATRIX *matrix)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_MultiplyTransform(&dev->iface, state, matrix);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_DrawPrimitive(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    DWORD fvf,
    void *verts,
    DWORD count,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_DrawPrimitive(&dev->iface, pt, fvf, verts, count, flags);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_DrawIndexedPrimitive(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    DWORD fvf,
    void *verts,
    DWORD vcount,
    WORD *indices,
    DWORD icount,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_DrawIndexedPrimitive(&dev->iface, pt, fvf, verts, vcount,
                                       indices, icount, flags);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetClipStatus(
    IDirect3DDevice3 *This,
    D3DCLIPSTATUS *cs)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_SetClipStatus(&dev->iface, cs);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetClipStatus(
    IDirect3DDevice3 *This,
    D3DCLIPSTATUS *cs)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_GetClipStatus(&dev->iface, cs);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_DrawPrimitiveStrided(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    DWORD fvf,
    D3DDRAWPRIMITIVESTRIDEDDATA *sd,
    DWORD count,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_DrawPrimitiveStrided(&dev->iface, pt, fvf, sd, count, flags);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_DrawIndexedPrimitiveStrided(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    DWORD fvf,
    D3DDRAWPRIMITIVESTRIDEDDATA *sd,
    DWORD vcount,
    WORD *indices,
    DWORD icount,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_DrawIndexedPrimitiveStrided(&dev->iface, pt, fvf, sd, vcount,
                                              indices, icount, flags);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_DrawPrimitiveVB(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    IDirect3DVertexBuffer *lpVB,
    DWORD start_vertex,
    DWORD vertex_count,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9D3DVertexBuffer *vb;
    BYTE *base;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    vb = vb_from_iface(lpVB);
    if (vb == NULL || vb->dd != dev->dd) {
        return DDERR_INVALIDPARAMS;
    }
    if (vb->locked != 0u) {
        return D3DERR_VERTEXBUFFERLOCKED;
    }
    if (start_vertex > vb->num_vertices ||
        vertex_count > vb->num_vertices - start_vertex) {
        return DDERR_INVALIDPARAMS;
    }
    base = vb->data + start_vertex * vb->stride;
    return d3ddev_DrawPrimitive(&dev->iface, pt, vb->fvf, base, vertex_count, flags);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_DrawIndexedPrimitiveVB(
    IDirect3DDevice3 *This,
    D3DPRIMITIVETYPE pt,
    IDirect3DVertexBuffer *lpVB,
    WORD *indices,
    DWORD index_count,
    DWORD flags)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9D3DVertexBuffer *vb;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    vb = vb_from_iface(lpVB);
    if (vb == NULL || vb->dd != dev->dd) {
        return DDERR_INVALIDPARAMS;
    }
    if (vb->locked != 0u) {
        return D3DERR_VERTEXBUFFERLOCKED;
    }
    return d3ddev_DrawIndexedPrimitive(&dev->iface, pt, vb->fvf, vb->data,
                                       vb->num_vertices, indices, index_count, flags);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_ComputeSphereVisibility(
    IDirect3DDevice3 *This,
    D3DVECTOR *centers,
    D3DVALUE *radii,
    DWORD count,
    DWORD flags,
    DWORD *ret)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_ComputeSphereVisibility(&dev->iface, centers, radii, count, flags, ret);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetTexture(
    IDirect3DDevice3 *This,
    DWORD stage,
    IDirect3DTexture2 **texture)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    IDirectDrawSurface7 *surf7 = NULL;
    HRESULT hr;

    if (texture != NULL) {
        *texture = NULL;
    }
    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (texture == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = d3ddev_GetTexture(&dev->iface, stage, &surf7);
    if (FAILED(hr) || surf7 == NULL) {
        return hr;
    }
    {
        G9DDSurface7 *surf = surface_from_iface(surf7);
        if (surf == NULL || (surf->caps.dwCaps & DDSCAPS_TEXTURE) == 0u) {
            IDirectDrawSurface7_Release(surf7);
            return DDERR_GENERIC;
        }
        /* Transfer the refcount returned by d3ddev_GetTexture to tex2 view. */
        *texture = &surf->tex2;
    }
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetTexture(
    IDirect3DDevice3 *This,
    DWORD stage,
    IDirect3DTexture2 *texture)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    G9DDSurface7 *surf = NULL;

    if (dev == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (texture != NULL) {
        surf = tex2_owner(texture);
        if (surf == NULL) {
            return DDERR_INVALIDPARAMS;
        }
    }
    return d3ddev_SetTexture(&dev->iface, stage, surf ? &surf->iface : NULL);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_GetTextureStageState(
    IDirect3DDevice3 *This,
    DWORD stage,
    D3DTEXTURESTAGESTATETYPE type,
    LPDWORD state)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_GetTextureStageState(&dev->iface, stage, type, state);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_SetTextureStageState(
    IDirect3DDevice3 *This,
    DWORD stage,
    D3DTEXTURESTAGESTATETYPE type,
    DWORD state)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_SetTextureStageState(&dev->iface, stage, type, state);
}

static HRESULT STDMETHODCALLTYPE d3d3dev_ValidateDevice(
    IDirect3DDevice3 *This,
    LPDWORD passes)
{
    G9DDD3DDevice7 *dev = d3ddev_from_d3d3(This);
    if (dev == NULL) return DDERR_INVALIDOBJECT;
    return d3ddev_ValidateDevice(&dev->iface, passes);
}

static const IDirect3DDevice3Vtbl g_d3ddev3_vtbl = {
    d3d3dev_QueryInterface,
    d3d3dev_AddRef,
    d3d3dev_Release,
    d3d3dev_GetCaps,
    d3d3dev_GetStats,
    d3d3dev_AddViewport,
    d3d3dev_DeleteViewport,
    d3d3dev_NextViewport,
    d3d3dev_EnumTextureFormats,
    d3d3dev_BeginScene,
    d3d3dev_EndScene,
    d3d3dev_GetDirect3D,
    d3d3dev_SetCurrentViewport,
    d3d3dev_GetCurrentViewport,
    d3d3dev_SetRenderTarget,
    d3d3dev_GetRenderTarget,
    d3d3dev_Begin,
    d3d3dev_BeginIndexed,
    d3d3dev_Vertex,
    d3d3dev_Index,
    d3d3dev_End,
    d3d3dev_GetRenderState,
    d3d3dev_SetRenderState,
    d3d3dev_GetLightState,
    d3d3dev_SetLightState,
    d3d3dev_SetTransform,
    d3d3dev_GetTransform,
    d3d3dev_MultiplyTransform,
    d3d3dev_DrawPrimitive,
    d3d3dev_DrawIndexedPrimitive,
    d3d3dev_SetClipStatus,
    d3d3dev_GetClipStatus,
    d3d3dev_DrawPrimitiveStrided,
    d3d3dev_DrawIndexedPrimitiveStrided,
    d3d3dev_DrawPrimitiveVB,
    d3d3dev_DrawIndexedPrimitiveVB,
    d3d3dev_ComputeSphereVisibility,
    d3d3dev_GetTexture,
    d3d3dev_SetTexture,
    d3d3dev_GetTextureStageState,
    d3d3dev_SetTextureStageState,
    d3d3dev_ValidateDevice
};

/* =========================================================================
 * IDirect3D3 (12 vtable slots, embedded in G9DirectDraw7)
 * ========================================================================= */

static HRESULT STDMETHODCALLTYPE d3d3_QueryInterface(
    IDirect3D3 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DirectDraw7 *dd;
    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;
    dd = dd_from_d3d3(This);
    if (dd == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    return dd_QueryInterface(&dd->iface, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE d3d3_AddRef(IDirect3D3 *This) {
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    if (dd == NULL) {
        return 0u;
    }
    return dd_AddRef(&dd->iface);
}

static ULONG STDMETHODCALLTYPE d3d3_Release(IDirect3D3 *This) {
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    if (dd == NULL) {
        return 0u;
    }
    return dd_Release(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE d3d3_EnumDevices(
    IDirect3D3 *This,
    LPD3DENUMDEVICESCALLBACK cb,
    void *ctx)
{
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    D3DDEVICEDESC7 desc7;
    D3DDEVICEDESC hal_desc;
    D3DDEVICEDESC hel_desc;
    GUID hal_guid;
    char desc_str[64];
    char name_str[32];

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (cb == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (!ensure_d3d_module(dd)) {
        return D3D_OK;
    }

    query_dd_d3d7_hal_caps(dd, &desc7);
    fill_d3d3_caps_from_7(&desc7, &hal_desc, &hel_desc);
    copy_bytes(&hal_guid, &g_iid_idirect3dhal, (DWORD)sizeof(GUID));
    copy_cstr(desc_str, (DWORD)sizeof(desc_str), g9_renderer());
    copy_cstr(name_str, (DWORD)sizeof(name_str), g9_renderer());

    (void)cb(&hal_guid, desc_str, name_str, &hal_desc, &hel_desc, ctx);
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3_CreateLight(
    IDirect3D3 *This,
    IDirect3DLight **light,
    IUnknown *outer)
{
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    G9D3DLight *l;

    if (light != NULL) {
        *light = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (outer != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (light == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    l = (G9D3DLight *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, (DWORD)sizeof(G9D3DLight));
    if (l == NULL) {
        return DDERR_OUTOFMEMORY;
    }
    l->iface.lpVtbl = (IDirect3DLightVtbl *)&g_d3dlight_vtbl;
    l->magic = G9DD_MAGIC_LGT;
    l->refcount = 1;
    l->dd = dd;
    l->data.dwSize = (DWORD)sizeof(D3DLIGHT2);
    atomic_add_u32(&dd->refcount, 1);
    l->next = g_live_lights;
    g_live_lights = l;

    *light = &l->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3_CreateMaterial(
    IDirect3D3 *This,
    IDirect3DMaterial3 **material,
    IUnknown *outer)
{
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    G9D3DMaterial3 *m;
    DWORD h;

    if (material != NULL) {
        *material = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (outer != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (material == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    m = (G9D3DMaterial3 *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                      (DWORD)sizeof(G9D3DMaterial3));
    if (m == NULL) {
        return DDERR_OUTOFMEMORY;
    }
    h = ++dd->next_mat_handle;
    if (h == 0u) {
        h = ++dd->next_mat_handle;
    }
    m->iface.lpVtbl = (IDirect3DMaterial3Vtbl *)&g_d3dmat3_vtbl;
    m->magic = G9DD_MAGIC_MAT3;
    m->refcount = 1;
    m->dd = dd;
    m->data.dwSize = (DWORD)sizeof(D3DMATERIAL);
    m->handle = (D3DMATERIALHANDLE)h;
    atomic_add_u32(&dd->refcount, 1);
    m->next = g_live_mats;
    g_live_mats = m;

    *material = &m->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3_CreateViewport(
    IDirect3D3 *This,
    IDirect3DViewport3 **viewport,
    IUnknown *outer)
{
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    G9D3DViewport3 *vp;

    if (viewport != NULL) {
        *viewport = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (outer != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (viewport == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    vp = (G9D3DViewport3 *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                       (DWORD)sizeof(G9D3DViewport3));
    if (vp == NULL) {
        return DDERR_OUTOFMEMORY;
    }
    vp->iface.lpVtbl = (IDirect3DViewport3Vtbl *)&g_d3dvp3_vtbl;
    vp->magic = G9DD_MAGIC_VP3;
    vp->refcount = 1;
    vp->dd = dd;
    vp->vp2.dwSize = (DWORD)sizeof(D3DVIEWPORT2);
    vp->vp2.dvClipX = -1.0f;
    vp->vp2.dvClipY = 1.0f;
    vp->vp2.dvClipWidth = 2.0f;
    vp->vp2.dvClipHeight = 2.0f;
    vp->vp2.dvMinZ = 0.0f;
    vp->vp2.dvMaxZ = 1.0f;
    atomic_add_u32(&dd->refcount, 1);
    vp->next = g_live_vps;
    g_live_vps = vp;

    *viewport = &vp->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3_FindDevice(
    IDirect3D3 *This,
    D3DFINDDEVICESEARCH *search,
    D3DFINDDEVICERESULT *result)
{
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    D3DDEVICEDESC7 desc7;
    D3DDEVICEDESC hal_desc;
    D3DDEVICEDESC hel_desc;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (search == NULL || result == NULL ||
        search->dwSize != (DWORD)sizeof(D3DFINDDEVICESEARCH) ||
        result->dwSize != (DWORD)sizeof(D3DFINDDEVICERESULT)) {
        return DDERR_INVALIDPARAMS;
    }
    if (!ensure_d3d_module(dd)) {
        return DDERR_NOTFOUND;
    }

    query_dd_d3d7_hal_caps(dd, &desc7);
    fill_d3d3_caps_from_7(&desc7, &hal_desc, &hel_desc);

    if ((search->dwFlags & D3DFDS_GUID) != 0u &&
        !guid_equal(&search->guid, &g_iid_idirect3dhal)) {
        return DDERR_NOTFOUND;
    }
    if ((search->dwFlags & D3DFDS_HARDWARE) != 0u && !search->bHardware) {
        return DDERR_NOTFOUND;
    }
    if ((search->dwFlags & D3DFDS_COLORMODEL) != 0u &&
        (search->dcmColorModel & D3DCOLOR_RGB) == 0u) {
        return DDERR_NOTFOUND;
    }
    if ((search->dwFlags & D3DFDS_TRIANGLES) != 0u) {
        const D3DPRIMCAPS *req = &search->dpcPrimCaps;
        const D3DPRIMCAPS *got = &hal_desc.dpcTriCaps;
        if ((search->dwFlags & D3DFDS_MISCCAPS) && (got->dwMiscCaps & req->dwMiscCaps) != req->dwMiscCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_RASTERCAPS) && (got->dwRasterCaps & req->dwRasterCaps) != req->dwRasterCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_ZCMPCAPS) && (got->dwZCmpCaps & req->dwZCmpCaps) != req->dwZCmpCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_ALPHACMPCAPS) && (got->dwAlphaCmpCaps & req->dwAlphaCmpCaps) != req->dwAlphaCmpCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_SRCBLENDCAPS) && (got->dwSrcBlendCaps & req->dwSrcBlendCaps) != req->dwSrcBlendCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_DSTBLENDCAPS) && (got->dwDestBlendCaps & req->dwDestBlendCaps) != req->dwDestBlendCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_SHADECAPS) && (got->dwShadeCaps & req->dwShadeCaps) != req->dwShadeCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_TEXTURECAPS) && (got->dwTextureCaps & req->dwTextureCaps) != req->dwTextureCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_TEXTUREFILTERCAPS) && (got->dwTextureFilterCaps & req->dwTextureFilterCaps) != req->dwTextureFilterCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_TEXTUREBLENDCAPS) && (got->dwTextureBlendCaps & req->dwTextureBlendCaps) != req->dwTextureBlendCaps) return DDERR_NOTFOUND;
        if ((search->dwFlags & D3DFDS_TEXTUREADDRESSCAPS) && (got->dwTextureAddressCaps & req->dwTextureAddressCaps) != req->dwTextureAddressCaps) return DDERR_NOTFOUND;
    }

    zero_bytes(result, (DWORD)sizeof(*result));
    result->dwSize = (DWORD)sizeof(D3DFINDDEVICERESULT);
    copy_bytes(&result->guid, &g_iid_idirect3dhal, (DWORD)sizeof(GUID));
    copy_bytes(&result->ddHwDesc, &hal_desc, (DWORD)sizeof(D3DDEVICEDESC));
    copy_bytes(&result->ddSwDesc, &hel_desc, (DWORD)sizeof(D3DDEVICEDESC));
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3_CreateDevice(
    IDirect3D3 *This,
    REFCLSID rclsid,
    IDirectDrawSurface4 *surface,
    IDirect3DDevice3 **device,
    IUnknown *outer)
{
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    G9DDSurface7 *target;
    IDirect3DDevice7 *dev7 = NULL;
    G9DDD3DDevice7 *wrap;
    HRESULT hr;

    if (device != NULL) {
        *device = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (outer != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (rclsid == NULL || surface == NULL || device == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    target = legacy4_owner(surface);
    if (target == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    hr = d3d7_CreateDevice(&dd->d3d7_iface, rclsid, &target->iface, &dev7);
    if (FAILED(hr) || dev7 == NULL) {
        return FAILED(hr) ? hr : D3DERR_INITFAILED;
    }
    wrap = d3ddev_from_iface(dev7);
    wrap->is_d3d3 = 1u;
    *device = &wrap->d3d3_iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3_CreateVertexBuffer(
    IDirect3D3 *This,
    D3DVERTEXBUFFERDESC *desc,
    IDirect3DVertexBuffer **buffer,
    DWORD flags,
    IUnknown *outer)
{
    const DWORD allowed_flags = (DWORD)(D3DDP_WAIT | D3DDP_OUTOFORDER | D3DDP_DONOTCLIP |
                                        D3DDP_DONOTUPDATEEXTENTS | D3DDP_DONOTLIGHT);
    const DWORD allowed_caps = (DWORD)(D3DVBCAPS_SYSTEMMEMORY | D3DVBCAPS_WRITEONLY |
                                       D3DVBCAPS_DONOTCLIP);
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    G9D3DVertexBuffer *vb;
    DWORD stride, byte_size;

    if (buffer != NULL) {
        *buffer = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (outer != NULL) {
        return CLASS_E_NOAGGREGATION;
    }
    if (desc == NULL || buffer == NULL ||
        desc->dwSize != (DWORD)sizeof(D3DVERTEXBUFFERDESC)) {
        return DDERR_INVALIDPARAMS;
    }
    if ((flags & ~allowed_flags) != 0u) {
        return DDERR_INVALIDPARAMS;
    }
    if ((desc->dwCaps & ~allowed_caps) != 0u) {
        return DDERR_INVALIDCAPS;
    }
    if (desc->dwNumVertices == 0u || desc->dwNumVertices > G9D3D_MAX_VERTICES) {
        return DDERR_INVALIDPARAMS;
    }
    stride = d3d3_fvf_stride(desc->dwFVF);
    if (stride == 0u) {
        return D3DERR_INVALIDVERTEXFORMAT;
    }

    byte_size = desc->dwNumVertices * stride;
    vb = (G9D3DVertexBuffer *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT,
                                          (DWORD)sizeof(G9D3DVertexBuffer));
    if (vb == NULL) {
        return DDERR_OUTOFMEMORY;
    }
    vb->data = (BYTE *)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, byte_size);
    if (vb->data == NULL) {
        GlobalFree(vb);
        return DDERR_OUTOFMEMORY;
    }

    vb->iface.lpVtbl = (IDirect3DVertexBufferVtbl *)&g_d3dvb_vtbl;
    vb->magic = G9DD_MAGIC_VB;
    vb->refcount = 1;
    vb->dd = dd;
    vb->caps = desc->dwCaps | (DWORD)D3DVBCAPS_SYSTEMMEMORY;
    vb->fvf = desc->dwFVF;
    vb->num_vertices = desc->dwNumVertices;
    vb->stride = stride;
    vb->byte_size = byte_size;
    atomic_add_u32(&dd->refcount, 1);
    vb->next = g_live_vbs;
    g_live_vbs = vb;

    *buffer = &vb->iface;
    return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE d3d3_EnumZBufferFormats(
    IDirect3D3 *This,
    REFCLSID device_iid,
    LPD3DENUMPIXELFORMATSCALLBACK cb,
    void *ctx)
{
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return d3d7_EnumZBufferFormats(&dd->d3d7_iface, device_iid, cb, ctx);
}

static HRESULT STDMETHODCALLTYPE d3d3_EvictManagedTextures(IDirect3D3 *This) {
    G9DirectDraw7 *dd = dd_from_d3d3(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return d3d7_EvictManagedTextures(&dd->d3d7_iface);
}

static const IDirect3D3Vtbl g_d3d3_vtbl = {
    d3d3_QueryInterface,
    d3d3_AddRef,
    d3d3_Release,
    d3d3_EnumDevices,
    d3d3_CreateLight,
    d3d3_CreateMaterial,
    d3d3_CreateViewport,
    d3d3_FindDevice,
    d3d3_CreateDevice,
    d3d3_CreateVertexBuffer,
    d3d3_EnumZBufferFormats,
    d3d3_EvictManagedTextures
};
