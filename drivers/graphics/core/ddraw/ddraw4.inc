/*
 * ddraw4.inc - Authentic 28-slot IDirectDraw4 COM view embedded in G9DirectDraw7.
 *
 * Shares COM IUnknown identity and reference count with IDirectDraw,
 * IDirectDraw2, IDirectDraw7, IDirect3D3, and IDirect3D7. Returns
 * IDirectDrawSurface4 views from surface-producing methods and enforces the
 * 1064-byte DDDEVICEIDENTIFIER ABI on GetDeviceIdentifier.
 */

static G9DirectDraw7 *dd_from_dd4(IDirectDraw4 *iface) {
    G9DirectDraw7 *cur;
    if (iface == NULL) {
        return NULL;
    }
    for (cur = g_live_dds; cur != NULL; cur = cur->next) {
        if (&cur->dd4_iface == iface && cur->magic == G9DD_MAGIC_DD && cur->refcount > 0) {
            return cur;
        }
    }
    return NULL;
}

static HRESULT STDMETHODCALLTYPE dd4_QueryInterface(
    IDirectDraw4 *This,
    REFIID riid,
    void **ppvObject)
{
    G9DirectDraw7 *dd;

    if (ppvObject == NULL) {
        return E_POINTER;
    }
    *ppvObject = NULL;

    dd = dd_from_dd4(This);
    if (dd == NULL || riid == NULL) {
        return E_INVALIDARG;
    }
    return dd_QueryInterface(&dd->iface, riid, ppvObject);
}

static ULONG STDMETHODCALLTYPE dd4_AddRef(IDirectDraw4 *This) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return 0u;
    }
    return dd_AddRef(&dd->iface);
}

static ULONG STDMETHODCALLTYPE dd4_Release(IDirectDraw4 *This) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return 0u;
    }
    return dd_Release(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd4_Compact(IDirectDraw4 *This) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_Compact(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd4_CreateClipper(
    IDirectDraw4 *This,
    DWORD dwFlags,
    LPDIRECTDRAWCLIPPER *lplpDDClipper,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        if (lplpDDClipper != NULL) *lplpDDClipper = NULL;
        return DDERR_INVALIDOBJECT;
    }
    return dd_CreateClipper(&dd->iface, dwFlags, lplpDDClipper, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd4_CreatePalette(
    IDirectDraw4 *This,
    DWORD dwFlags,
    LPPALETTEENTRY lpColorTable,
    LPDIRECTDRAWPALETTE *lplpDDPalette,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (lplpDDPalette != NULL) {
        *lplpDDPalette = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_CreatePalette(&dd->iface, dwFlags, lpColorTable, lplpDDPalette, pUnkOuter);
}

static HRESULT STDMETHODCALLTYPE dd4_CreateSurface(
    IDirectDraw4 *This,
    LPDDSURFACEDESC2 lpDDSurfaceDesc,
    LPDIRECTDRAWSURFACE4 *lplpDDSurface,
    IUnknown *pUnkOuter)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    IDirectDrawSurface7 *surf7 = NULL;
    HRESULT hr;

    if (lplpDDSurface != NULL) {
        *lplpDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpDDSurface == NULL) {
        return DDERR_INVALIDPARAMS;
    }

    hr = dd_CreateSurface(&dd->iface, lpDDSurfaceDesc, &surf7, pUnkOuter);
    if (FAILED(hr)) {
        return hr;
    }
    /* Transfer the initial reference to the IDirectDrawSurface4 view. */
    *lplpDDSurface = &surface_from_iface(surf7)->v4;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd4_DuplicateSurface(
    IDirectDraw4 *This,
    LPDIRECTDRAWSURFACE4 lpDDSurface,
    LPDIRECTDRAWSURFACE4 *lplpDupDDSurface)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    (void)lpDDSurface;
    if (lplpDupDDSurface != NULL) {
        *lplpDupDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return DDERR_UNSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE dd4_EnumDisplayModes(
    IDirectDraw4 *This,
    DWORD dwFlags,
    LPDDSURFACEDESC2 lpDDSurfaceDesc,
    LPVOID lpContext,
    LPDDENUMMODESCALLBACK2 lpEnumModesCallback)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_EnumDisplayModes(&dd->iface, dwFlags, lpDDSurfaceDesc,
                               lpContext, lpEnumModesCallback);
}

static HRESULT STDMETHODCALLTYPE dd4_EnumSurfaces(
    IDirectDraw4 *This,
    DWORD dwFlags,
    LPDDSURFACEDESC2 lpDDSD,
    LPVOID lpContext,
    LPDDENUMSURFACESCALLBACK2 lpEnumSurfacesCallback)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    G9DDSurface7 **arr = NULL;
    DWORD count = 0u, i;
    HRESULT hr;

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lpEnumSurfacesCallback == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    if (lpDDSD != NULL && lpDDSD->dwSize != (DWORD)sizeof(DDSURFACEDESC2)) {
        return DDERR_INVALIDPARAMS;
    }

    hr = collect_matching_surfaces(dd, dwFlags, lpDDSD, &arr, &count);
    if (FAILED(hr) || count == 0u) {
        return hr;
    }
    for (i = 0u; i < count; ++i) {
        DDSURFACEDESC2 desc;
        fill_surface_desc(arr[i], &desc);
        if (lpEnumSurfacesCallback(&arr[i]->v4, &desc, lpContext) == DDENUMRET_CANCEL) {
            DWORD j;
            for (j = i + 1u; j < count; ++j) {
                IDirectDrawSurface7_Release(&arr[j]->iface);
            }
            break;
        }
    }
    GlobalFree(arr);
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd4_FlipToGDISurface(IDirectDraw4 *This) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_FlipToGDISurface(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd4_GetCaps(
    IDirectDraw4 *This,
    LPDDCAPS lpDDDriverCaps,
    LPDDCAPS lpDDHELCaps)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetCaps(&dd->iface, lpDDDriverCaps, lpDDHELCaps);
}

static HRESULT STDMETHODCALLTYPE dd4_GetDisplayMode(
    IDirectDraw4 *This,
    LPDDSURFACEDESC2 lpDDSurfaceDesc)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetDisplayMode(&dd->iface, lpDDSurfaceDesc);
}

static HRESULT STDMETHODCALLTYPE dd4_GetFourCCCodes(
    IDirectDraw4 *This,
    LPDWORD lpNumCodes,
    LPDWORD lpCodes)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetFourCCCodes(&dd->iface, lpNumCodes, lpCodes);
}

static HRESULT STDMETHODCALLTYPE dd4_GetGDISurface(
    IDirectDraw4 *This,
    LPDIRECTDRAWSURFACE4 *lplpGDIDDSurface)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    G9DDSurface7 *gdi;

    if (lplpGDIDDSurface != NULL) {
        *lplpGDIDDSurface = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (lplpGDIDDSurface == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    gdi = dd_current_gdi_surface(dd);
    if (gdi == NULL) {
        return DDERR_NOTFOUND;
    }
    atomic_add_u32(&gdi->refcount, 1);
    *lplpGDIDDSurface = &gdi->v4;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd4_GetMonitorFrequency(
    IDirectDraw4 *This,
    LPDWORD lpdwFrequency)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetMonitorFrequency(&dd->iface, lpdwFrequency);
}

static HRESULT STDMETHODCALLTYPE dd4_GetScanLine(
    IDirectDraw4 *This,
    LPDWORD lpdwScanLine)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetScanLine(&dd->iface, lpdwScanLine);
}

static HRESULT STDMETHODCALLTYPE dd4_GetVerticalBlankStatus(
    IDirectDraw4 *This,
    WINBOOL *lpbIsInVB)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetVerticalBlankStatus(&dd->iface, lpbIsInVB);
}

static HRESULT STDMETHODCALLTYPE dd4_Initialize(IDirectDraw4 *This, GUID *lpGUID) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_Initialize(&dd->iface, lpGUID);
}

static HRESULT STDMETHODCALLTYPE dd4_RestoreDisplayMode(IDirectDraw4 *This) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_RestoreDisplayMode(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd4_SetCooperativeLevel(
    IDirectDraw4 *This,
    HWND hWnd,
    DWORD dwFlags)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_SetCooperativeLevel(&dd->iface, hWnd, dwFlags);
}

static HRESULT STDMETHODCALLTYPE dd4_SetDisplayMode(
    IDirectDraw4 *This,
    DWORD dwWidth,
    DWORD dwHeight,
    DWORD dwBPP,
    DWORD dwRefreshRate,
    DWORD dwFlags)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_SetDisplayMode(&dd->iface, dwWidth, dwHeight, dwBPP,
                             dwRefreshRate, dwFlags);
}

static HRESULT STDMETHODCALLTYPE dd4_WaitForVerticalBlank(
    IDirectDraw4 *This,
    DWORD dwFlags,
    HANDLE hEvent)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_WaitForVerticalBlank(&dd->iface, dwFlags, hEvent);
}

static HRESULT STDMETHODCALLTYPE dd4_GetAvailableVidMem(
    IDirectDraw4 *This,
    LPDDSCAPS2 lpDDCaps,
    LPDWORD lpdwTotal,
    LPDWORD lpdwFree)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_GetAvailableVidMem(&dd->iface, lpDDCaps, lpdwTotal, lpdwFree);
}

static HRESULT STDMETHODCALLTYPE dd4_GetSurfaceFromDC(
    IDirectDraw4 *This,
    HDC hdc,
    LPDIRECTDRAWSURFACE4 *pSurf)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);
    IDirectDrawSurface7 *surf7 = NULL;
    HRESULT hr;

    if (pSurf != NULL) {
        *pSurf = NULL;
    }
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (pSurf == NULL) {
        return DDERR_INVALIDPARAMS;
    }
    hr = dd_GetSurfaceFromDC(&dd->iface, hdc, &surf7);
    if (FAILED(hr)) {
        return hr;
    }
    *pSurf = &surface_from_iface(surf7)->v4;
    return DD_OK;
}

static HRESULT STDMETHODCALLTYPE dd4_RestoreAllSurfaces(IDirectDraw4 *This) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_RestoreAllSurfaces(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd4_TestCooperativeLevel(IDirectDraw4 *This) {
    G9DirectDraw7 *dd = dd_from_dd4(This);
    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    return dd_TestCooperativeLevel(&dd->iface);
}

static HRESULT STDMETHODCALLTYPE dd4_GetDeviceIdentifier(
    IDirectDraw4 *This,
    LPDDDEVICEIDENTIFIER pDDDI,
    DWORD dwFlags)
{
    G9DirectDraw7 *dd = dd_from_dd4(This);

    if (dd == NULL) {
        return DDERR_INVALIDOBJECT;
    }
    if (pDDDI == NULL || (dwFlags & ~(DWORD)DDGDI_GETHOSTIDENTIFIER) != 0u) {
        return DDERR_INVALIDPARAMS;
    }

    zero_bytes(pDDDI, (DWORD)sizeof(*pDDDI));
    copy_cstr(pDDDI->szDriver, MAX_DDDEVICEID_STRING, "G9XGPU.DLL");
    copy_cstr(pDDDI->szDescription, MAX_DDDEVICEID_STRING, g9_renderer());
    pDDDI->liDriverVersion.HighPart = 0x00040000;
    pDDDI->liDriverVersion.LowPart = 0x00010000;
    copy_bytes(&pDDDI->guidDeviceIdentifier, &g_guid_g9ddraw_dev, (DWORD)sizeof(GUID));
    return DD_OK;
}

static const IDirectDraw4Vtbl g_dd4_vtbl = {
    dd4_QueryInterface,
    dd4_AddRef,
    dd4_Release,
    dd4_Compact,
    dd4_CreateClipper,
    dd4_CreatePalette,
    dd4_CreateSurface,
    dd4_DuplicateSurface,
    dd4_EnumDisplayModes,
    dd4_EnumSurfaces,
    dd4_FlipToGDISurface,
    dd4_GetCaps,
    dd4_GetDisplayMode,
    dd4_GetFourCCCodes,
    dd4_GetGDISurface,
    dd4_GetMonitorFrequency,
    dd4_GetScanLine,
    dd4_GetVerticalBlankStatus,
    dd4_Initialize,
    dd4_RestoreDisplayMode,
    dd4_SetCooperativeLevel,
    dd4_SetDisplayMode,
    dd4_WaitForVerticalBlank,
    dd4_GetAvailableVidMem,
    dd4_GetSurfaceFromDC,
    dd4_RestoreAllSurfaces,
    dd4_TestCooperativeLevel,
    dd4_GetDeviceIdentifier
};
