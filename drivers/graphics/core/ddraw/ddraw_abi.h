/*
 * ddraw_abi.h - Authentic DirectDraw / Direct3D 7 IID constants and
 * compile-time ABI layout checks for Glass9x DDRAW.DLL.
 */
#ifndef GLASS9X_DDRAW_ABI_H
#define GLASS9X_DDRAW_ABI_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0400
#endif
#ifndef _WIN32_WINDOWS
#define _WIN32_WINDOWS 0x0400
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0400
#endif
#ifndef DIRECTDRAW_VERSION
#define DIRECTDRAW_VERSION 0x0700
#endif
#ifndef DIRECT3D_VERSION
#define DIRECT3D_VERSION 0x0700
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif

#ifdef G9DD_HOST_E2E
#include "host_win32_shim.h"
#else
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#endif

/* DirectX 1 DDCAPS size (ends right before DDCAPS_DX3::dwSVBCaps). */
#define G9DD_DDCAPS_DX1_SIZE 172u

#if defined(__i386__)
/* Compile-time ABI layout checks against authentic <ddraw.h> / <d3d.h>. */
typedef char g9dd_chk_ddsd1_size[(sizeof(DDSURFACEDESC) == 108u) ? 1 : -1];
typedef char g9dd_chk_ddsd2_size[(sizeof(DDSURFACEDESC2) == 124u) ? 1 : -1];
typedef char g9dd_chk_ddpf_size[(sizeof(DDPIXELFORMAT) == 32u) ? 1 : -1];
typedef char g9dd_chk_ddbltfx_size[(sizeof(DDBLTFX) == 100u) ? 1 : -1];
typedef char g9dd_chk_ddscaps1_size[(sizeof(DDSCAPS) == 4u) ? 1 : -1];
typedef char g9dd_chk_ddscaps2_size[(sizeof(DDSCAPS2) == 16u) ? 1 : -1];
typedef char g9dd_chk_ddcaps1_off[(__builtin_offsetof(DDCAPS_DX7, dwSVBCaps) == G9DD_DDCAPS_DX1_SIZE) ? 1 : -1];
typedef char g9dd_chk_ddcaps1_dx3[(__builtin_offsetof(DDCAPS_DX3, dwSVBCaps) == G9DD_DDCAPS_DX1_SIZE) ? 1 : -1];
typedef char g9dd_chk_ddcaps1_dx5[(__builtin_offsetof(DDCAPS_DX5, dwSVBCaps) == G9DD_DDCAPS_DX1_SIZE) ? 1 : -1];
typedef char g9dd_chk_ddcaps_old3[(__builtin_offsetof(DDCAPS_DX7, ddsOldCaps) == __builtin_offsetof(DDCAPS_DX3, ddsCaps)) ? 1 : -1];
typedef char g9dd_chk_ddcaps_old5[(__builtin_offsetof(DDCAPS_DX7, ddsOldCaps) == __builtin_offsetof(DDCAPS_DX5, ddsCaps)) ? 1 : -1];
typedef char g9dd_chk_ddcaps_vp3[(__builtin_offsetof(DDCAPS_DX7, dwMaxVideoPorts) == __builtin_offsetof(DDCAPS_DX3, dwReserved4)) ? 1 : -1];
typedef char g9dd_chk_ddcaps3_size[(sizeof(DDCAPS_DX3) == 316u) ? 1 : -1];
typedef char g9dd_chk_ddcaps5_size[(sizeof(DDCAPS_DX5) == 364u) ? 1 : -1];
typedef char g9dd_chk_ddcaps6_size[(sizeof(DDCAPS_DX6) == 380u) ? 1 : -1];
typedef char g9dd_chk_ddcaps7_size[(sizeof(DDCAPS_DX7) == 380u) ? 1 : -1];
typedef char g9dd_chk_dddi1_size[(sizeof(DDDEVICEIDENTIFIER) == 1064u) ? 1 : -1];
typedef char g9dd_chk_dddi2_size[(sizeof(DDDEVICEIDENTIFIER2) == 1072u) ? 1 : -1];
typedef char g9dd_chk_dddi_prefix[(__builtin_offsetof(DDDEVICEIDENTIFIER2, dwWHQLLevel) == sizeof(DDDEVICEIDENTIFIER)) ? 1 : -1];
typedef char g9dd_chk_d3ddesc3_size[(sizeof(D3DDEVICEDESC) == 252u) ? 1 : -1];
typedef char g9dd_chk_d3ddesc7_size[(sizeof(D3DDEVICEDESC7) == 236u) ? 1 : -1];
typedef char g9dd_chk_d3dfind_s_size[(sizeof(D3DFINDDEVICESEARCH) == 92u) ? 1 : -1];
typedef char g9dd_chk_d3dfind_r_size[(sizeof(D3DFINDDEVICERESULT) == 524u) ? 1 : -1];
typedef char g9dd_chk_d3dvp1_size[(sizeof(D3DVIEWPORT) == 44u) ? 1 : -1];
typedef char g9dd_chk_d3dvp2_size[(sizeof(D3DVIEWPORT2) == 44u) ? 1 : -1];
typedef char g9dd_chk_d3dmat1_size[(sizeof(D3DMATERIAL) == 80u) ? 1 : -1];
typedef char g9dd_chk_d3dlt1_size[(sizeof(D3DLIGHT) == 76u) ? 1 : -1];
typedef char g9dd_chk_d3dlt2_size[(sizeof(D3DLIGHT2) == 80u) ? 1 : -1];
typedef char g9dd_chk_d3dvbd_size[(sizeof(D3DVERTEXBUFFERDESC) == 16u) ? 1 : -1];

typedef char g9dd_chk_dd1vtbl_slots[(sizeof(IDirectDrawVtbl) == 23u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_dd2vtbl_slots[(sizeof(IDirectDraw2Vtbl) == 24u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_dd4vtbl_slots[(sizeof(IDirectDraw4Vtbl) == 28u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_sf1vtbl_slots[(sizeof(IDirectDrawSurfaceVtbl) == 36u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_sf2vtbl_slots[(sizeof(IDirectDrawSurface2Vtbl) == 39u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_sf3vtbl_slots[(sizeof(IDirectDrawSurface3Vtbl) == 40u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_sf4vtbl_slots[(sizeof(IDirectDrawSurface4Vtbl) == 45u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_dd7vtbl_slots[(sizeof(IDirectDraw7Vtbl) == 30u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_sf7vtbl_slots[(sizeof(IDirectDrawSurface7Vtbl) == 49u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_clvtbl_slots[(sizeof(IDirectDrawClipperVtbl) == 9u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3d3vtbl_slots[(sizeof(IDirect3D3Vtbl) == 12u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3ddev3_slots[(sizeof(IDirect3DDevice3Vtbl) == 42u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3dvp3_slots[(sizeof(IDirect3DViewport3Vtbl) == 21u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3dmat3_slots[(sizeof(IDirect3DMaterial3Vtbl) == 6u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3dlt_slots[(sizeof(IDirect3DLightVtbl) == 6u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3dtex2_slots[(sizeof(IDirect3DTexture2Vtbl) == 6u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3dvb_slots[(sizeof(IDirect3DVertexBufferVtbl) == 8u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3d7vtbl_slots[(sizeof(IDirect3D7Vtbl) == 8u * sizeof(void *)) ? 1 : -1];
typedef char g9dd_chk_d3ddev7_slots[(sizeof(IDirect3DDevice7Vtbl) == 49u * sizeof(void *)) ? 1 : -1];
#endif

/*
 * Standard COM / DirectDraw / Direct3D 7 GUID initializers so freestanding
 * no-CRT builds do not need uuid.lib or dxguid.lib.
 */
#define G9DD_IID_IUNKNOWN_INIT \
    { 0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u } }

#define G9DD_IID_IDIRECTDRAW_INIT \
    { 0x6C14DB80u, 0xA733u, 0x11CEu, { 0xA5u, 0x21u, 0x00u, 0x20u, 0xAFu, 0x0Bu, 0xE5u, 0x60u } }

#define G9DD_IID_IDIRECTDRAW4_INIT \
    { 0x9c59509au, 0x39bdu, 0x11d1u, { 0x8cu, 0x4au, 0x00u, 0xc0u, 0x4fu, 0xd9u, 0x30u, 0xc5u } }

#define G9DD_IID_IDIRECTDRAW7_INIT \
    { 0x15e65ec0u, 0x3b9cu, 0x11d2u, { 0xb9u, 0x2fu, 0x00u, 0x60u, 0x97u, 0x97u, 0xeau, 0x5bu } }

#define G9DD_IID_IDIRECTDRAWSURFACE7_INIT \
    { 0x06675a80u, 0x3b9bu, 0x11d2u, { 0xb9u, 0x2fu, 0x00u, 0x60u, 0x97u, 0x97u, 0xeau, 0x5bu } }

#define G9DD_IID_IDIRECTDRAWCLIPPER_INIT \
    { 0x6C14DB85u, 0xA733u, 0x11CEu, { 0xA5u, 0x21u, 0x00u, 0x20u, 0xAFu, 0x0Bu, 0xE5u, 0x60u } }

#define G9DD_IID_IDIRECT3D3_INIT \
    { 0xbb223240u, 0xe72bu, 0x11d0u, { 0xa9u, 0xb4u, 0x00u, 0xaau, 0x00u, 0xc0u, 0x99u, 0x3eu } }

#define G9DD_IID_IDIRECT3DDEVICE3_INIT \
    { 0xb0ab3b60u, 0x33d7u, 0x11d1u, { 0xa9u, 0x81u, 0x00u, 0xc0u, 0x4fu, 0xd7u, 0xb1u, 0x74u } }

#define G9DD_IID_IDIRECT3DVIEWPORT3_INIT \
    { 0xb0ab3b61u, 0x33d7u, 0x11d1u, { 0xa9u, 0x81u, 0x00u, 0xc0u, 0x4fu, 0xd7u, 0xb1u, 0x74u } }

#define G9DD_IID_IDIRECT3DMATERIAL3_INIT \
    { 0xca9c46f4u, 0xd3c5u, 0x11d1u, { 0xb7u, 0x5au, 0x00u, 0x60u, 0x08u, 0x52u, 0xb3u, 0x12u } }

#define G9DD_IID_IDIRECT3DLIGHT_INIT \
    { 0x4417C142u, 0x33ADu, 0x11CFu, { 0x81u, 0x6Fu, 0x00u, 0x00u, 0xC0u, 0x20u, 0x15u, 0x6Eu } }

#define G9DD_IID_IDIRECT3DTEXTURE2_INIT \
    { 0x93281502u, 0x8CF8u, 0x11D0u, { 0x89u, 0xABu, 0x00u, 0xA0u, 0xC9u, 0x05u, 0x41u, 0x29u } }

#define G9DD_IID_IDIRECT3DVERTEXBUFFER_INIT \
    { 0x7a503555u, 0x4a83u, 0x11d1u, { 0xa5u, 0xdbu, 0x00u, 0xa0u, 0xc9u, 0x03u, 0x67u, 0xf8u } }

#define G9DD_IID_IDIRECT3D7_INIT \
    { 0xf5049e77u, 0x4861u, 0x11d2u, { 0xa4u, 0x07u, 0x00u, 0xa0u, 0xc9u, 0x06u, 0x29u, 0xa8u } }

#define G9DD_IID_IDIRECT3DDEVICE7_INIT \
    { 0xf5049e79u, 0x4861u, 0x11d2u, { 0xa4u, 0x07u, 0x00u, 0xa0u, 0xc9u, 0x06u, 0x29u, 0xa8u } }

#define G9DD_IID_IDIRECT3DHALDEVICE_INIT \
    { 0x84E63dE0u, 0x46AAu, 0x11CFu, { 0x81u, 0x6Fu, 0x00u, 0x00u, 0xC0u, 0x20u, 0x15u, 0x6Eu } }

/* Original Glass9x inner D3D7 device CLSID & DDRAW adapter identifier. */
#define G9DD_CLSID_G9D3D7_INNER_INIT \
    { 0x47394433u, 0x4437u, 0x4739u, { 0x98u, 0x01u, 0x47u, 0x39u, 0x44u, 0x33u, 0x44u, 0x37u } }

#define G9DD_GUID_ADAPTER_INIT \
    { 0x47394444u, 0x4437u, 0x4739u, { 0x98u, 0x02u, 0x47u, 0x39u, 0x44u, 0x44u, 0x52u, 0x37u } }

#endif /* GLASS9X_DDRAW_ABI_H */
