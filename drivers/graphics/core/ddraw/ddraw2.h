static G9DirectDraw7 *dd_from_dd2(IDirectDraw2 *iface) {
    G9DirectDraw7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_dds; cur != NULL; cur = cur->next) {
        if (&cur->dd2_iface == iface && cur->magic == G9DD_MAGIC_DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static HRESULT STDMETHODCALLTYPE dd2_QueryInterface(IDirectDraw2 *This, REFIID riid, void **ppvObject) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_QueryInterface(dd ? &dd->dd1_iface : NULL, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE dd2_AddRef(IDirectDraw2 *This) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_AddRef(dd ? &dd->dd1_iface : NULL);
}

static ULONG STDMETHODCALLTYPE dd2_Release(IDirectDraw2 *This) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_Release(dd ? &dd->dd1_iface : NULL);
}

static HRESULT STDMETHODCALLTYPE dd2_Compact(IDirectDraw2 *This) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_Compact(dd ? &dd->dd1_iface : NULL);
}

static HRESULT STDMETHODCALLTYPE dd2_CreateClipper(IDirectDraw2 *This, DWORD dwFlags, LPDIRECTDRAWCLIPPER *lplpDDClipper, IUnknown *pUnkOuter) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_CreateClipper(dd ? &dd->dd1_iface : NULL, dwFlags, lplpDDClipper, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd2_CreatePalette(IDirectDraw2 *This, DWORD dwFlags, LPPALETTEENTRY lpColorTable, LPDIRECTDRAWPALETTE *lplpDDPalette, IUnknown *pUnkOuter) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_CreatePalette(dd ? &dd->dd1_iface : NULL, dwFlags, lpColorTable, lplpDDPalette, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd2_CreateSurface(IDirectDraw2 *This, LPDDSURFACEDESC lpDDSurfaceDesc, LPDIRECTDRAWSURFACE *lplpDDSurface, IUnknown *pUnkOuter) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_CreateSurface(dd ? &dd->dd1_iface : NULL, lpDDSurfaceDesc, lplpDDSurface, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd2_DuplicateSurface(IDirectDraw2 *This, LPDIRECTDRAWSURFACE lpDDSurface, LPDIRECTDRAWSURFACE *lplpDupDDSurface) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_DuplicateSurface(dd ? &dd->dd1_iface : NULL, lpDDSurface, lplpDupDDSurface);
}

static HRESULT STDMETHODCALLTYPE dd2_EnumDisplayModes(IDirectDraw2 *This, DWORD dwFlags, LPDDSURFACEDESC lpDDSurfaceDesc, LPVOID lpContext, LPDDENUMMODESCALLBACK lpEnumModesCallback) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_EnumDisplayModes(dd ? &dd->dd1_iface : NULL, dwFlags, lpDDSurfaceDesc, lpContext, lpEnumModesCallback);
}

static HRESULT STDMETHODCALLTYPE dd2_EnumSurfaces(IDirectDraw2 *This, DWORD dwFlags, LPDDSURFACEDESC lpDDSD, LPVOID lpContext, LPDDENUMSURFACESCALLBACK lpEnumSurfacesCallback) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_EnumSurfaces(dd ? &dd->dd1_iface : NULL, dwFlags, lpDDSD, lpContext, lpEnumSurfacesCallback);
}

static HRESULT STDMETHODCALLTYPE dd2_FlipToGDISurface(IDirectDraw2 *This) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_FlipToGDISurface(dd ? &dd->dd1_iface : NULL);
}

static HRESULT STDMETHODCALLTYPE dd2_GetCaps(IDirectDraw2 *This, LPDDCAPS lpDDDriverCaps, LPDDCAPS lpDDHELCaps) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_GetCaps(dd ? &dd->dd1_iface : NULL, lpDDDriverCaps, lpDDHELCaps);
}

static HRESULT STDMETHODCALLTYPE dd2_GetDisplayMode(IDirectDraw2 *This, LPDDSURFACEDESC lpDDSurfaceDesc) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_GetDisplayMode(dd ? &dd->dd1_iface : NULL, lpDDSurfaceDesc);
}

static HRESULT STDMETHODCALLTYPE dd2_GetFourCCCodes(IDirectDraw2 *This, LPDWORD lpNumCodes, LPDWORD lpCodes) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_GetFourCCCodes(dd ? &dd->dd1_iface : NULL, lpNumCodes, lpCodes);
}

static HRESULT STDMETHODCALLTYPE dd2_GetGDISurface(IDirectDraw2 *This, LPDIRECTDRAWSURFACE *lplpGDIDDSurface) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_GetGDISurface(dd ? &dd->dd1_iface : NULL, lplpGDIDDSurface);
}

static HRESULT STDMETHODCALLTYPE dd2_GetMonitorFrequency(IDirectDraw2 *This, LPDWORD lpdwFrequency) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_GetMonitorFrequency(dd ? &dd->dd1_iface : NULL, lpdwFrequency);
}

static HRESULT STDMETHODCALLTYPE dd2_GetScanLine(IDirectDraw2 *This, LPDWORD lpdwScanLine) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_GetScanLine(dd ? &dd->dd1_iface : NULL, lpdwScanLine);
}

static HRESULT STDMETHODCALLTYPE dd2_GetVerticalBlankStatus(IDirectDraw2 *This, WINBOOL *lpbIsInVB) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_GetVerticalBlankStatus(dd ? &dd->dd1_iface : NULL, lpbIsInVB);
}

static HRESULT STDMETHODCALLTYPE dd2_Initialize(IDirectDraw2 *This, GUID *lpGUID) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_Initialize(dd ? &dd->dd1_iface : NULL, lpGUID);
}

static HRESULT STDMETHODCALLTYPE dd2_RestoreDisplayMode(IDirectDraw2 *This) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_RestoreDisplayMode(dd ? &dd->dd1_iface : NULL);
}

static HRESULT STDMETHODCALLTYPE dd2_SetCooperativeLevel(IDirectDraw2 *This, HWND hWnd, DWORD dwFlags) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_SetCooperativeLevel(dd ? &dd->dd1_iface : NULL, hWnd, dwFlags);
}

static HRESULT STDMETHODCALLTYPE dd2_SetDisplayMode(IDirectDraw2 *This, DWORD width,
    DWORD height, DWORD bpp, DWORD refresh, DWORD flags) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    if (!dd) return DDERR_INVALIDOBJECT;
    return dd_SetDisplayMode(&dd->iface, width, height, bpp, refresh, flags);
}

static HRESULT STDMETHODCALLTYPE dd2_WaitForVerticalBlank(IDirectDraw2 *This, DWORD dwFlags, HANDLE hEvent) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    return dd1_WaitForVerticalBlank(dd ? &dd->dd1_iface : NULL, dwFlags, hEvent);
}

static HRESULT STDMETHODCALLTYPE dd2_GetAvailableVidMem(IDirectDraw2 *This,
    DDSCAPS *caps, DWORD *total, DWORD *available) {
    G9DirectDraw7 *dd = dd_from_dd2(This);
    DDSCAPS2 converted = {0};
    if (!dd) return DDERR_INVALIDOBJECT;
    if (!caps) return DDERR_INVALIDPARAMS;
    converted.dwCaps = caps->dwCaps;
    return dd_GetAvailableVidMem(&dd->iface, &converted, total, available);
}

static const IDirectDraw2Vtbl g_dd2_vtbl = {
    dd2_QueryInterface,
    dd2_AddRef,
    dd2_Release,
    dd2_Compact,
    dd2_CreateClipper,
    dd2_CreatePalette,
    dd2_CreateSurface,
    dd2_DuplicateSurface,
    dd2_EnumDisplayModes,
    dd2_EnumSurfaces,
    dd2_FlipToGDISurface,
    dd2_GetCaps,
    dd2_GetDisplayMode,
    dd2_GetFourCCCodes,
    dd2_GetGDISurface,
    dd2_GetMonitorFrequency,
    dd2_GetScanLine,
    dd2_GetVerticalBlankStatus,
    dd2_Initialize,
    dd2_RestoreDisplayMode,
    dd2_SetCooperativeLevel,
    dd2_SetDisplayMode,
    dd2_WaitForVerticalBlank,
    dd2_GetAvailableVidMem
};
