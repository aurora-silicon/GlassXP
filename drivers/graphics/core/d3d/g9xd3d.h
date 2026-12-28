#ifndef GLASS9X_D3D7_H
#define GLASS9X_D3D7_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0400
#endif
#ifndef _WIN32_WINDOWS
#define _WIN32_WINDOWS 0x0400
#endif
#ifndef DIRECT3D_VERSION
#define DIRECT3D_VERSION 0x0700
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include <windows.h>
#include <d3d.h>

#ifdef __cplusplus
extern "C" {
#endif

#define G9D3D_LIGHTS       8u
#define G9D3D_MAX_WIDTH    640u
#define G9D3D_MAX_HEIGHT   480u
#define G9D3D_MAX_VERTICES 65535u
#define G9D3D_MAX_INDICES  196605u
#define G9D3D_MAX_TEX_DIM  256u
#define G9D3D_UV_LIMIT     32.0f

/*
 * Standard Direct3D 7, DirectDraw 7, and IUnknown IID initializers so no-CRT
 * clients can invoke QueryInterface without linking uuid.lib or dxguid.lib.
 */
#define G9D3D_IID_IUNKNOWN_INIT \
    { 0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u } }

#define G9D3D_IID_IDIRECT3DDEVICE7_INIT \
    { 0xf5049e79u, 0x4861u, 0x11d2u, { 0xa4u, 0x07u, 0x00u, 0xa0u, 0xc9u, 0x06u, 0x29u, 0xa8u } }

#define G9D3D_IID_IDIRECTDRAWSURFACE7_INIT \
    { 0x06675a80u, 0x3b9bu, 0x11d2u, { 0xb9u, 0x2fu, 0x00u, 0x60u, 0x97u, 0x97u, 0xeau, 0x5bu } }

/*
 * Glass9x Direct3D 7 fixed-function converter API (unlit XYZ transform,
 * viewport, homogeneous frustum clipping, and TL rasterization).
 *
 * One active IDirect3DDevice7 context per process, backed by G9XGPU.DLL.
 * The returned interface exposes the standard Direct3D 7 IDirect3DDevice7
 * COM vtable (49 stdcall methods) with explicit error HRESULTs on unsupported
 * methods, lighting requests, and unsupported render states.
 */
HRESULT WINAPI G9D3DCreateDevice7(DWORD width, DWORD height, IDirect3DDevice7 **ppDevice);
HRESULT WINAPI G9D3DPresent(IDirect3DDevice7 *pDevice, HDC hdc, INT x, INT y);
HRESULT WINAPI G9D3DReadPixel(IDirect3DDevice7 *pDevice, DWORD x, DWORD y, D3DCOLOR *pColor);

#ifdef __cplusplus
}
#endif

#endif /* GLASS9X_D3D7_H */
