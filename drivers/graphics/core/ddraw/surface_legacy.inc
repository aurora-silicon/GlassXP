/* Included once for each legacy surface type. Keep the COM signatures
 * distinct. All views share one refcount, parent, lock and backing image. */
#if LS_VER == 4
#define LS_DESC DDSURFACEDESC2
#define LS_CAPS DDSCAPS2
#define LS_CALLBACK LPDDENUMSURFACESCALLBACK2
#define LS_CB_MEMBER v4
#define LS_UNLOCK LPRECT
#else
#define LS_DESC DDSURFACEDESC
#define LS_CAPS DDSCAPS
#define LS_CALLBACK LPDDENUMSURFACESCALLBACK
#define LS_CB_MEMBER v1
#define LS_UNLOCK LPVOID
#endif

static G9DDSurface7 *LS_FN(owner)(LS_IFACE *view) {
    for (G9DDSurface7 *it = g_live_surfaces; it; it = it->next) {
        if (&it->LS_MEMBER == view && it->magic == G9DD_MAGIC_SURF && it->refcount > 0)
            return it;
    }
    return NULL;
}

static HRESULT STDMETHODCALLTYPE LS_FN(QueryInterface)(LS_IFACE *This, REFIID riid, void **ppvObject) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_QueryInterface(&self->iface, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE LS_FN(AddRef)(LS_IFACE *This) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return 0u;
    return surf_AddRef(&self->iface);
}

static ULONG STDMETHODCALLTYPE LS_FN(Release)(LS_IFACE *This) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return 0u;
    return surf_Release(&self->iface);
}

static HRESULT STDMETHODCALLTYPE LS_FN(AddAttachedSurface)(LS_IFACE *This, LS_IFACE *lpDDSAttachedSurface) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    G9DDSurface7 *other = LS_FN(owner)(lpDDSAttachedSurface);
    if (lpDDSAttachedSurface && !other) return DDERR_INVALIDOBJECT;
    return surf_AddAttachedSurface(&self->iface, other ? &other->iface : NULL);
}

static HRESULT STDMETHODCALLTYPE LS_FN(AddOverlayDirtyRect)(LS_IFACE *This, LPRECT lpRect) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_AddOverlayDirtyRect(&self->iface, lpRect);
}

static HRESULT STDMETHODCALLTYPE LS_FN(Blt)(LS_IFACE *This, LPRECT lpDestRect, LS_IFACE *lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwFlags, LPDDBLTFX lpDDBltFx) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    G9DDSurface7 *other = LS_FN(owner)(lpDDSrcSurface);
    if (lpDDSrcSurface && !other) return DDERR_INVALIDOBJECT;
    return surf_Blt(&self->iface, lpDestRect, other ? &other->iface : NULL, lpSrcRect, dwFlags, lpDDBltFx);
}

static HRESULT STDMETHODCALLTYPE LS_FN(BltBatch)(LS_IFACE *This, LPDDBLTBATCH lpDDBltBatch, DWORD dwCount, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_BltBatch(&self->iface, lpDDBltBatch, dwCount, dwFlags);
}

static HRESULT STDMETHODCALLTYPE LS_FN(BltFast)(LS_IFACE *This, DWORD dwX, DWORD dwY, LS_IFACE *lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwTrans) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    G9DDSurface7 *other = LS_FN(owner)(lpDDSrcSurface);
    if (lpDDSrcSurface && !other) return DDERR_INVALIDOBJECT;
    return surf_BltFast(&self->iface, dwX, dwY, other ? &other->iface : NULL, lpSrcRect, dwTrans);
}

static HRESULT STDMETHODCALLTYPE LS_FN(DeleteAttachedSurface)(LS_IFACE *This, DWORD dwFlags, LS_IFACE *lpDDSAttachedSurface) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    G9DDSurface7 *other = LS_FN(owner)(lpDDSAttachedSurface);
    if (lpDDSAttachedSurface && !other) return DDERR_INVALIDOBJECT;
    return surf_DeleteAttachedSurface(&self->iface, dwFlags, other ? &other->iface : NULL);
}

static HRESULT STDMETHODCALLTYPE LS_FN(EnumAttachedSurfaces)(LS_IFACE *This, LPVOID lpContext, LS_CALLBACK lpEnumSurfacesCallback) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    G9DDSurface7 *attached[2];
    DWORD count, i;
    if (!self) return DDERR_INVALIDOBJECT;
    if (!lpEnumSurfacesCallback) return DDERR_INVALIDPARAMS;
    count = collect_attached_surfaces(self, attached, 2u);
    for (i = 0u; i < count; ++i) {
        DDSURFACEDESC2 full;
        LS_DESC desc;
        fill_surface_desc(attached[i], &full);
        copy_bytes(&desc, &full, (DWORD)sizeof(LS_DESC));
        desc.dwSize = (DWORD)sizeof(LS_DESC);
        if (lpEnumSurfacesCallback(&attached[i]->LS_CB_MEMBER, &desc, lpContext) == DDENUMRET_CANCEL) {
            DWORD j;
            for (j = i + 1u; j < count; ++j) {
                IDirectDrawSurface7_Release(&attached[j]->iface);
            }
            break;
        }
    }
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE LS_FN(EnumOverlayZOrders)(LS_IFACE *This, DWORD dwFlags, LPVOID lpContext, LS_CALLBACK lpfnCallback) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    (void)dwFlags; (void)lpContext; (void)lpfnCallback;
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE LS_FN(Flip)(LS_IFACE *This, LS_IFACE *lpDDSurfaceTargetOverride, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    G9DDSurface7 *other = LS_FN(owner)(lpDDSurfaceTargetOverride);
    if (lpDDSurfaceTargetOverride && !other) return DDERR_INVALIDOBJECT;
    return surf_Flip(&self->iface, other ? &other->iface : NULL, dwFlags);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetAttachedSurface)(LS_IFACE *This, LS_CAPS *lpDDSCaps, LS_IFACE **lplpDDAttachedSurface) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    IDirectDrawSurface7 *attached = NULL;
    DDSCAPS2 caps = {0};
    if (!lplpDDAttachedSurface) return DDERR_INVALIDPARAMS;
    *lplpDDAttachedSurface = NULL;
    if (!lpDDSCaps) return DDERR_INVALIDPARAMS;
    copy_bytes(&caps, lpDDSCaps, (DWORD)sizeof(LS_CAPS));
    HRESULT hr = surf_GetAttachedSurface(&self->iface, &caps, &attached);
    if (SUCCEEDED(hr)) *lplpDDAttachedSurface = &surface_from_iface(attached)->LS_MEMBER;
    return hr;
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetBltStatus)(LS_IFACE *This, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetBltStatus(&self->iface, dwFlags);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetCaps)(LS_IFACE *This, LS_CAPS *lpDDSCaps) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    if (!lpDDSCaps) return DDERR_INVALIDPARAMS;
    copy_bytes(lpDDSCaps, &self->caps, (DWORD)sizeof(LS_CAPS));
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetClipper)(LS_IFACE *This, LPDIRECTDRAWCLIPPER *lplpDDClipper) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetClipper(&self->iface, lplpDDClipper);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetColorKey)(LS_IFACE *This, DWORD dwFlags, LPDDCOLORKEY lpDDColorKey) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetColorKey(&self->iface, dwFlags, lpDDColorKey);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetDC)(LS_IFACE *This, HDC *lphDC) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetDC(&self->iface, lphDC);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetFlipStatus)(LS_IFACE *This, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetFlipStatus(&self->iface, dwFlags);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetOverlayPosition)(LS_IFACE *This, LPLONG lplX, LPLONG lplY) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetOverlayPosition(&self->iface, lplX, lplY);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetPalette)(LS_IFACE *This, LPDIRECTDRAWPALETTE *lplpDDPalette) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetPalette(&self->iface, lplpDDPalette);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetPixelFormat)(LS_IFACE *This, LPDDPIXELFORMAT lpDDPixelFormat) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetPixelFormat(&self->iface, lpDDPixelFormat);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetSurfaceDesc)(LS_IFACE *This, LS_DESC *lpDDSurfaceDesc) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    if (!lpDDSurfaceDesc || lpDDSurfaceDesc->dwSize != (DWORD)sizeof(LS_DESC))
        return DDERR_INVALIDPARAMS;
    DDSURFACEDESC2 tmp = {0};
    tmp.dwSize = (DWORD)sizeof(tmp);
    HRESULT hr = surf_GetSurfaceDesc(&self->iface, &tmp);
    if (SUCCEEDED(hr)) {
        copy_bytes(lpDDSurfaceDesc, &tmp, (DWORD)sizeof(LS_DESC));
        lpDDSurfaceDesc->dwSize = (DWORD)sizeof(LS_DESC);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE LS_FN(Initialize)(LS_IFACE *This, LPDIRECTDRAW lpDD, LS_DESC *lpDDSurfaceDesc) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    (void)lpDD; (void)lpDDSurfaceDesc;
    return DDERR_ALREADYINITIALIZED;
}

static HRESULT STDMETHODCALLTYPE LS_FN(IsLost)(LS_IFACE *This) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_IsLost(&self->iface);
}

static HRESULT STDMETHODCALLTYPE LS_FN(Lock)(LS_IFACE *This, LPRECT lpDestRect, LS_DESC *lpDDSurfaceDesc, DWORD dwFlags, HANDLE hEvent) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    if (!lpDDSurfaceDesc || lpDDSurfaceDesc->dwSize != (DWORD)sizeof(LS_DESC))
        return DDERR_INVALIDPARAMS;
    DDSURFACEDESC2 tmp = {0};
    tmp.dwSize = (DWORD)sizeof(tmp);
    HRESULT hr = surf_Lock(&self->iface, lpDestRect, &tmp, dwFlags, hEvent);
    if (SUCCEEDED(hr)) {
        copy_bytes(lpDDSurfaceDesc, &tmp, (DWORD)sizeof(LS_DESC));
        lpDDSurfaceDesc->dwSize = (DWORD)sizeof(LS_DESC);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE LS_FN(ReleaseDC)(LS_IFACE *This, HDC hDC) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_ReleaseDC(&self->iface, hDC);
}

static HRESULT STDMETHODCALLTYPE LS_FN(Restore)(LS_IFACE *This) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_Restore(&self->iface);
}

static HRESULT STDMETHODCALLTYPE LS_FN(SetClipper)(LS_IFACE *This, LPDIRECTDRAWCLIPPER lpDDClipper) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_SetClipper(&self->iface, lpDDClipper);
}

static HRESULT STDMETHODCALLTYPE LS_FN(SetColorKey)(LS_IFACE *This, DWORD dwFlags, LPDDCOLORKEY lpDDColorKey) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_SetColorKey(&self->iface, dwFlags, lpDDColorKey);
}

static HRESULT STDMETHODCALLTYPE LS_FN(SetOverlayPosition)(LS_IFACE *This, LONG lX, LONG lY) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_SetOverlayPosition(&self->iface, lX, lY);
}

static HRESULT STDMETHODCALLTYPE LS_FN(SetPalette)(LS_IFACE *This, LPDIRECTDRAWPALETTE lpDDPalette) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_SetPalette(&self->iface, lpDDPalette);
}

static HRESULT STDMETHODCALLTYPE LS_FN(Unlock)(LS_IFACE *This, LS_UNLOCK data) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
#if LS_VER == 4
    return surf_Unlock(&self->iface, data);
#else
    if (self->locked && data && data != self->lock_ptr) return DDERR_INVALIDPARAMS;
    return surf_Unlock(&self->iface, NULL);
#endif
}

static HRESULT STDMETHODCALLTYPE LS_FN(UpdateOverlay)(LS_IFACE *This, LPRECT lpSrcRect, LS_IFACE *lpDDDestSurface, LPRECT lpDestRect, DWORD dwFlags, LPDDOVERLAYFX lpDDOverlayFx) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    G9DDSurface7 *other = LS_FN(owner)(lpDDDestSurface);
    if (lpDDDestSurface && !other) return DDERR_INVALIDOBJECT;
    return surf_UpdateOverlay(&self->iface, lpSrcRect, other ? &other->iface : NULL, lpDestRect, dwFlags, lpDDOverlayFx);
}

static HRESULT STDMETHODCALLTYPE LS_FN(UpdateOverlayDisplay)(LS_IFACE *This, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_UpdateOverlayDisplay(&self->iface, dwFlags);
}

static HRESULT STDMETHODCALLTYPE LS_FN(UpdateOverlayZOrder)(LS_IFACE *This, DWORD dwFlags, LS_IFACE *lpDDSReference) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    G9DDSurface7 *other = LS_FN(owner)(lpDDSReference);
    if (lpDDSReference && !other) return DDERR_INVALIDOBJECT;
    return surf_UpdateOverlayZOrder(&self->iface, dwFlags, other ? &other->iface : NULL);
}

#if LS_VER >= 2
static HRESULT STDMETHODCALLTYPE LS_FN(GetDDInterface)(LS_IFACE *This, LPVOID *lplpDD) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    if (!lplpDD) return DDERR_INVALIDPARAMS;
    atomic_add_u32(&self->dd->refcount, 1);
#if LS_VER == 4
    *lplpDD = &self->dd->dd4_iface;
#else
    *lplpDD = &self->dd->dd1_iface;
#endif
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE LS_FN(PageLock)(LS_IFACE *This, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_PageLock(&self->iface, dwFlags);
}

static HRESULT STDMETHODCALLTYPE LS_FN(PageUnlock)(LS_IFACE *This, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_PageUnlock(&self->iface, dwFlags);
}

#if LS_VER >= 3
static HRESULT STDMETHODCALLTYPE LS_FN(SetSurfaceDesc)(LS_IFACE *This, LS_DESC *lpDDSD, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    (void)lpDDSD; (void)dwFlags;
    return DDERR_UNSUPPORTED;
}

#if LS_VER >= 4
static HRESULT STDMETHODCALLTYPE LS_FN(SetPrivateData)(LS_IFACE *This, REFGUID tag, LPVOID pData, DWORD cbSize, DWORD dwFlags) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_SetPrivateData(&self->iface, tag, pData, cbSize, dwFlags);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetPrivateData)(LS_IFACE *This, REFGUID tag, LPVOID pBuffer, LPDWORD pcbBufferSize) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetPrivateData(&self->iface, tag, pBuffer, pcbBufferSize);
}

static HRESULT STDMETHODCALLTYPE LS_FN(FreePrivateData)(LS_IFACE *This, REFGUID tag) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_FreePrivateData(&self->iface, tag);
}

static HRESULT STDMETHODCALLTYPE LS_FN(GetUniquenessValue)(LS_IFACE *This, LPDWORD pValue) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_GetUniquenessValue(&self->iface, pValue);
}

static HRESULT STDMETHODCALLTYPE LS_FN(ChangeUniquenessValue)(LS_IFACE *This) {
    G9DDSurface7 *self = LS_FN(owner)(This);
    if (!self) return DDERR_INVALIDOBJECT;
    return surf_ChangeUniquenessValue(&self->iface);
}

#endif
#endif
#endif

static const LS_VT LS_FN(vt) = {
    LS_FN(QueryInterface),
    LS_FN(AddRef),
    LS_FN(Release),
    LS_FN(AddAttachedSurface),
    LS_FN(AddOverlayDirtyRect),
    LS_FN(Blt),
    LS_FN(BltBatch),
    LS_FN(BltFast),
    LS_FN(DeleteAttachedSurface),
    LS_FN(EnumAttachedSurfaces),
    LS_FN(EnumOverlayZOrders),
    LS_FN(Flip),
    LS_FN(GetAttachedSurface),
    LS_FN(GetBltStatus),
    LS_FN(GetCaps),
    LS_FN(GetClipper),
    LS_FN(GetColorKey),
    LS_FN(GetDC),
    LS_FN(GetFlipStatus),
    LS_FN(GetOverlayPosition),
    LS_FN(GetPalette),
    LS_FN(GetPixelFormat),
    LS_FN(GetSurfaceDesc),
    LS_FN(Initialize),
    LS_FN(IsLost),
    LS_FN(Lock),
    LS_FN(ReleaseDC),
    LS_FN(Restore),
    LS_FN(SetClipper),
    LS_FN(SetColorKey),
    LS_FN(SetOverlayPosition),
    LS_FN(SetPalette),
    LS_FN(Unlock),
    LS_FN(UpdateOverlay),
    LS_FN(UpdateOverlayDisplay),
    LS_FN(UpdateOverlayZOrder),
#if LS_VER >= 2
    LS_FN(GetDDInterface),
    LS_FN(PageLock),
    LS_FN(PageUnlock),
#if LS_VER >= 3
    LS_FN(SetSurfaceDesc),
#if LS_VER >= 4
    LS_FN(SetPrivateData),
    LS_FN(GetPrivateData),
    LS_FN(FreePrivateData),
    LS_FN(GetUniquenessValue),
    LS_FN(ChangeUniquenessValue),
#endif
#endif
#endif
};
#undef LS_VER
#undef LS_IFACE
#undef LS_VT
#undef LS_MEMBER
#undef LS_FN
#undef LS_DESC
#undef LS_CAPS
#undef LS_CALLBACK
#undef LS_CB_MEMBER
#undef LS_UNLOCK
