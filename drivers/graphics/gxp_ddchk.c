/* GlassXP NT5 standard DirectDraw 7 + Direct3D 7 app-local smoke check (GXPDDCHK.EXE).
 *
 * Linked strictly against app-local DDRAW.DLL (libddraw.a) + system
 * USER32/KERNEL32 with zero private imports, zero CRT, and zero Ring-3
 * port I/O instructions.
 *
 * Stage beside app-local DDRAW.DLL + G9XD3D.DLL + GXPGPU.DLL on Windows 2000
 * Pro SP4 or XP Pro SP3 and run from a command prompt:
 *   GXPDDCHK.EXE [/hw]
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#define DIRECTDRAW_VERSION 0x0700
#define DIRECT3D_VERSION 0x0700
#define COBJMACROS
#include <windows.h>
#include "../../include/gxp_os.h"
#include <ddraw.h>
#include <d3d.h>

#define CHK_W 320u
#define CHK_H 240u

static volatile DWORD g_data_anchor = 0x44444331u;

static const GUID k_iid_dd7 =
    { 0x15e65ec0u, 0x3b9cu, 0x11d2u, { 0xb9u, 0x2fu, 0x00u, 0x60u, 0x97u, 0x97u, 0xeau, 0x5bu } };
static const GUID k_iid_d3d7 =
    { 0xf5049e77u, 0x4861u, 0x11d2u, { 0xa4u, 0x07u, 0x00u, 0xa0u, 0xc9u, 0x06u, 0x29u, 0xa8u } };
static const GUID k_iid_hal =
    { 0x84e63de0u, 0x46aau, 0x11cfu, { 0x81u, 0x6fu, 0x00u, 0x00u, 0xc0u, 0x20u, 0x15u, 0x6eu } };

static void zero_bytes(void *ptr, unsigned n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    unsigned i;
    for (i = 0u; i < n; ++i)
        p[i] = 0u;
}

static void copy_str(char *dst, unsigned cap, const char *src) {
    unsigned i = 0u;
    if (cap == 0u) return;
    if (src) {
        while (src[i] && i + 1u < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

static int guid_eq(const GUID *a, const GUID *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    unsigned i;
    for (i = 0u; i < (unsigned)sizeof(GUID); ++i) {
        if (pa[i] != pb[i]) return 0;
    }
    return 1;
}

static void out_str(const char *s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD len = (DWORD)lstrlenA(s);
    DWORD written = 0u;
    if (len == 0u) return;
    if (h == INVALID_HANDLE_VALUE || h == NULL ||
        !WriteFile(h, s, len, &written, NULL) || written != len) {
        ExitProcess(99u);
    }
}

static int str_eq(const char *a, const char *b) {
    unsigned i = 0u;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return 0;
        ++i;
    }
    return (a[i] == '\0' && b[i] == '\0') ? 1 : 0;
}

static int path_dir_eq_ci(const char *a, const char *b) {
    DWORD la = (DWORD)lstrlenA(a);
    DWORD lb = (DWORD)lstrlenA(b);
    DWORD i;
    while (la > 0u && a[la - 1u] != '\\' && a[la - 1u] != '/') --la;
    while (lb > 0u && b[lb - 1u] != '\\' && b[lb - 1u] != '/') --lb;
    if (la == 0u || la != lb) return 0;
    for (i = 0u; i < la; ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca == '/') ca = '\\';
        if (cb == '/') cb = '\\';
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
    }
    return 1;
}

static int is_module_app_local(const char *mod_name) {
    char exe_path[MAX_PATH];
    char mod_path[MAX_PATH];
    HMODULE hm = GetModuleHandleA(mod_name);
    if (!hm) return 0;
    if (GetModuleFileNameA(NULL, exe_path, (DWORD)sizeof(exe_path)) == 0u)
        return 0;
    if (GetModuleFileNameA(hm, mod_path, (DWORD)sizeof(mod_path)) == 0u)
        return 0;
    return path_dir_eq_ci(exe_path, mod_path);
}

static void pump_messages(HWND hwnd) {
    MSG msg;
    int i;
    for (i = 0; i < 64 && PeekMessageA(&msg, hwnd, 0u, 0u, PM_REMOVE); ++i) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

static int parse_require_hw(void) {
    const char *p = GetCommandLineA();
    if (!p) return 0;
    if (*p == '"') {
        ++p;
        while (*p && *p != '"') ++p;
        if (*p == '"') ++p;
    } else {
        while (*p && *p != ' ' && *p != '\t') ++p;
    }
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if ((p[0] == '/' || p[0] == '-') &&
            (p[1] == 'h' || p[1] == 'H') &&
            (p[2] == 'w' || p[2] == 'W') &&
            (p[3] == '\0' || p[3] == ' ' || p[3] == '\t')) {
            return 1;
        }
        while (*p && *p != ' ' && *p != '\t') ++p;
    }
    return 0;
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

typedef struct {
    int found_hal;
    DWORD dev_caps;
    char name[64];
    char desc[96];
} D3D7EnumInfo;

static HRESULT CALLBACK d3d7_enum_cb(char *desc_str, char *name_str,
                                     D3DDEVICEDESC7 *desc, void *ctx) {
    D3D7EnumInfo *info = (D3D7EnumInfo *)ctx;
    if (info && desc && guid_eq(&desc->deviceGUID, &k_iid_hal)) {
        info->found_hal = 1;
        info->dev_caps = desc->dwDevCaps;
        copy_str(info->name, (unsigned)sizeof(info->name), name_str);
        copy_str(info->desc, (unsigned)sizeof(info->desc), desc_str);
    }
    return D3DENUMRET_OK;
}

static int read_surface_px(IDirectDrawSurface7 *surf, DWORD x, DWORD y, DWORD *out_px) {
    DDSURFACEDESC2 ddsd;
    RECT r;
    zero_bytes(&ddsd, (unsigned)sizeof(ddsd));
    ddsd.dwSize = (DWORD)sizeof(ddsd);
    r.left = (LONG)x; r.top = (LONG)y; r.right = (LONG)(x + 1u); r.bottom = (LONG)(y + 1u);
    if (FAILED(IDirectDrawSurface7_Lock(surf, &r, &ddsd, DDLOCK_READONLY | DDLOCK_WAIT, NULL)))
        return 0;
    if (!ddsd.lpSurface || ddsd.ddpfPixelFormat.dwRGBBitCount != 32u) {
        IDirectDrawSurface7_Unlock(surf, &r);
        return 0;
    }
    *out_px = *(const DWORD *)ddsd.lpSurface;
    if (FAILED(IDirectDrawSurface7_Unlock(surf, &r)))
        return 0;
    return 1;
}

static int check_surface_px(IDirectDrawSurface7 *surf, DWORD x, DWORD y, DWORD want_rgb) {
    DWORD px = 0u;
    if (!read_surface_px(surf, x, y, &px)) {
        char line[96];
        wsprintfA(line, "PIXEL_LOCK_FAIL=(%lu,%lu)\r\n",
                  (unsigned long)x, (unsigned long)y);
        out_str(line);
        return 0;
    }
    if ((px & 0x00ffffffu) != want_rgb) {
        char line[128];
        wsprintfA(line, "PIXEL_MISMATCH=(%lu,%lu) got=0x%06lX exp=0x%06lX\r\n",
                  (unsigned long)x, (unsigned long)y,
                  (unsigned long)(px & 0x00ffffffu),
                  (unsigned long)want_rgb);
        out_str(line);
        return 0;
    }
    return 1;
}

void entry(void) {
    OSVERSIONINFOA ovi;
    WNDCLASSA wc;
    RECT rc;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                  WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    HINSTANCE hinst;
    HWND hwnd = NULL;
    IDirectDraw7 *dd = NULL;
    IDirectDrawSurface7 *primary = NULL;
    IDirectDrawSurface7 *offscreen = NULL;
    IDirectDrawSurface7 *tex = NULL;
    IDirectDrawSurface7 *rt = NULL;
    IDirectDrawClipper *clipper = NULL;
    IDirect3D7 *d3d = NULL;
    IDirect3DDevice7 *d3ddev = NULL;
    DDDEVICEIDENTIFIER2 ddi;
    DDCAPS hal_caps, hel_caps;
    D3D7EnumInfo ed;
    D3DDEVICEDESC7 dev_caps;
    DDSURFACEDESC2 ddsd;
    DDBLTFX fx;
    POINT pt;
    RECT dst_rc, src_rc;
    HRESULT hr;
    int req_hw = parse_require_hw();
    int dd_local, gpu_local, d3d_local;
    int class_reg = 0;
    char line[256];
    DWORD exit_code = 0u;

    (void)g_data_anchor;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    GXP_OS_INFO os;
    gxp_os_query(&os);
    if (!gxp_os_is_supported_client(&os)) {
        out_str("RESULT=FAIL\r\nSTAGE=UnsupportedOS\r\n");
        ExitProcess(1u);
    }
    zero_bytes(&ovi, (unsigned)sizeof(ovi));
    ovi.dwOSVersionInfoSize = (DWORD)sizeof(ovi);
    (void)GetVersionExA(&ovi);
    dd_local = is_module_app_local("DDRAW.DLL");
    gpu_local = is_module_app_local("GXPGPU.DLL");
    wsprintfA(line, "OS=NT %lu.%lu.%lu (%s)\r\nDDRAW_APP_LOCAL=%d\r\nGPU_APP_LOCAL=%d\r\n",
              (unsigned long)os.major,
              (unsigned long)os.minor,
              (unsigned long)os.build,
              ovi.szCSDVersion[0] ? ovi.szCSDVersion : "RTM",
              dd_local,
              gpu_local);
    out_str(line);
    if (req_hw && (!dd_local || !gpu_local)) {
        out_str("RESULT=FAIL\r\nSTAGE=RequireAppLocalDDraw\r\n");
        ExitProcess(4u);
    }

    hinst = GetModuleHandleA(NULL);
    zero_bytes(&wc, (unsigned)sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = "GlassXPDDChkWnd";
    if (!RegisterClassA(&wc)) {
        out_str("RESULT=FAIL\r\nSTAGE=RegisterClassA\r\n");
        ExitProcess(1u);
    }
    class_reg = 1;

    rc.left = 0; rc.top = 0; rc.right = (LONG)CHK_W; rc.bottom = (LONG)CHK_H;
    AdjustWindowRect(&rc, style, FALSE);
    hwnd = CreateWindowExA(WS_EX_TOPMOST, wc.lpszClassName, "GlassXP DD/D3D Check",
                           style | WS_VISIBLE,
                           32, 32, rc.right - rc.left, rc.bottom - rc.top,
                           NULL, NULL, hinst, NULL);
    if (!hwnd) {
        out_str("RESULT=FAIL\r\nSTAGE=CreateWindowExA\r\n");
        exit_code = 2u;
        goto cleanup;
    }
    ShowWindow(hwnd, SW_SHOWNA);
    UpdateWindow(hwnd);
    pump_messages(hwnd);

    zero_bytes(&rc, (unsigned)sizeof(rc));
    if (!GetClientRect(hwnd, &rc) ||
        (DWORD)(rc.right - rc.left) != CHK_W || (DWORD)(rc.bottom - rc.top) != CHK_H) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=ClientRect (%ldx%ld)\r\n",
                  (long)(rc.right - rc.left), (long)(rc.bottom - rc.top));
        out_str(line);
        exit_code = 2u;
        goto cleanup;
    }

    hr = DirectDrawCreateEx(NULL, (LPVOID *)&dd, &k_iid_dd7, NULL);
    if (FAILED(hr) || !dd) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=DirectDrawCreateEx (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 3u;
        goto cleanup;
    }

    zero_bytes(&ddi, (unsigned)sizeof(ddi));
    hr = IDirectDraw7_GetDeviceIdentifier(dd, &ddi, 0u);
    if (FAILED(hr)) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=GetDeviceIdentifier (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 4u;
        goto cleanup;
    }
    wsprintfA(line, "DD_DRIVER=%s\r\nDD_DESC=%s\r\n", ddi.szDriver, ddi.szDescription);
    out_str(line);
    if (req_hw && (!str_eq(ddi.szDescription, "Apple M3 Max") ||
                   !str_eq(ddi.szDriver, "GXPGPU.DLL"))) {
        out_str("RESULT=FAIL\r\nSTAGE=RequireHardwareDesc\r\n");
        exit_code = 4u;
        goto cleanup;
    }

    hr = IDirectDraw7_SetCooperativeLevel(dd, hwnd, DDSCL_NORMAL);
    if (FAILED(hr)) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=SetCooperativeLevel (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 5u;
        goto cleanup;
    }

    zero_bytes(&hal_caps, (unsigned)sizeof(hal_caps));
    zero_bytes(&hel_caps, (unsigned)sizeof(hel_caps));
    hal_caps.dwSize = (DWORD)sizeof(hal_caps);
    hel_caps.dwSize = (DWORD)sizeof(hel_caps);
    hr = IDirectDraw7_GetCaps(dd, &hal_caps, &hel_caps);
    if (FAILED(hr)) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=GetCaps (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 5u;
        goto cleanup;
    }
    wsprintfA(line, "DD_HAL_CAPS=0x%08lX\r\nDD_HAL_CKEY=0x%08lX\r\nDD_HAL_FX=0x%08lX\r\n",
              (unsigned long)hal_caps.dwCaps,
              (unsigned long)hal_caps.dwCKeyCaps,
              (unsigned long)hal_caps.dwFXCaps);
    out_str(line);
    if (req_hw) {
        const DWORD req_dd_caps = (DWORD)(DDCAPS_BLT | DDCAPS_BLTCOLORFILL |
                                          DDCAPS_COLORKEY | DDCAPS_BLTSTRETCH |
                                          DDCAPS_3D);
        if ((hal_caps.dwCaps & DDCAPS_NOHARDWARE) != 0u ||
            (hal_caps.dwCaps & req_dd_caps) != req_dd_caps) {
            out_str("RESULT=FAIL\r\nSTAGE=RequireDDrawHWCaps\r\n");
            exit_code = 4u;
            goto cleanup;
        }
    }

    /* Require IDirect3D7 and probe live HAL identification via sibling G9XD3D.DLL. */
    hr = IDirectDraw7_QueryInterface(dd, &k_iid_d3d7, (LPVOID *)&d3d);
    if (FAILED(hr) || !d3d) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=D3D7QueryInterface (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 13u;
        goto cleanup;
    }
    d3d_local = is_module_app_local("G9XD3D.DLL");
    wsprintfA(line, "D3D_APP_LOCAL=%d\r\n", d3d_local);
    out_str(line);
    if (req_hw && !d3d_local) {
        out_str("RESULT=FAIL\r\nSTAGE=RequireAppLocalD3D7\r\n");
        exit_code = 13u;
        goto cleanup;
    }

    zero_bytes(&ed, (unsigned)sizeof(ed));
    hr = IDirect3D7_EnumDevices(d3d, d3d7_enum_cb, &ed);
    if (FAILED(hr) || !ed.found_hal ||
        (ed.dev_caps & (D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_DRAWPRIMTLVERTEX)) !=
            (D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_DRAWPRIMTLVERTEX)) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=D3D7EnumDevices (hr=0x%08lX hal=%d caps=0x%08lX)\r\n",
                  (unsigned long)hr, ed.found_hal, (unsigned long)ed.dev_caps);
        out_str(line);
        exit_code = 13u;
        goto cleanup;
    }
    wsprintfA(line, "D3D7_HAL_NAME=%s\r\nD3D7_HAL_DESC=%s\r\nD3D7_HAL_CAPS=0x%08lX\r\n",
              ed.name, ed.desc, (unsigned long)ed.dev_caps);
    out_str(line);
    if (req_hw && (!str_eq(ed.desc, "Apple M3 Max") || !str_eq(ed.name, "Apple M3 Max"))) {
        out_str("RESULT=FAIL\r\nSTAGE=RequireD3D7HardwareDesc\r\n");
        exit_code = 4u;
        goto cleanup;
    }

    zero_bytes(&ddsd, (unsigned)sizeof(ddsd));
    ddsd.dwSize = (DWORD)sizeof(ddsd);
    ddsd.dwFlags = DDSD_CAPS;
    ddsd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_3DDEVICE;
    hr = IDirectDraw7_CreateSurface(dd, &ddsd, &primary, NULL);
    if (FAILED(hr) || !primary) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=CreatePrimary (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 6u;
        goto cleanup;
    }

    if (FAILED(IDirectDraw7_CreateClipper(dd, 0u, &clipper, NULL)) ||
        FAILED(IDirectDrawClipper_SetHWnd(clipper, 0u, hwnd)) ||
        FAILED(IDirectDrawSurface7_SetClipper(primary, clipper))) {
        out_str("RESULT=FAIL\r\nSTAGE=Clipper\r\n");
        exit_code = 7u;
        goto cleanup;
    }

    /* 300x32 offscreen surface exercises >256px tiled g9_blit seam. */
    zero_bytes(&ddsd, (unsigned)sizeof(ddsd));
    ddsd.dwSize = (DWORD)sizeof(ddsd);
    ddsd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    ddsd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    ddsd.dwWidth = 300u;
    ddsd.dwHeight = 32u;
    hr = IDirectDraw7_CreateSurface(dd, &ddsd, &offscreen, NULL);
    if (FAILED(hr) || !offscreen) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=CreateOffscreen (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 8u;
        goto cleanup;
    }

    zero_bytes(&ddsd, (unsigned)sizeof(ddsd));
    ddsd.dwSize = (DWORD)sizeof(ddsd);
    if (FAILED(IDirectDrawSurface7_Lock(offscreen, NULL, &ddsd, DDLOCK_WRITEONLY | DDLOCK_WAIT, NULL)) ||
        !ddsd.lpSurface || ddsd.ddpfPixelFormat.dwRGBBitCount != 32u) {
        out_str("RESULT=FAIL\r\nSTAGE=LockOffscreen\r\n");
        exit_code = 9u;
        goto cleanup;
    }
    {
        DWORD y, x;
        for (y = 0u; y < 32u; ++y) {
            DWORD *row = (DWORD *)((BYTE *)ddsd.lpSurface + y * (DWORD)ddsd.lPitch);
            for (x = 0u; x < 300u; ++x)
                row[x] = (x < 256u) ? 0x002288ccu : 0x00ee6611u;
        }
    }
    IDirectDrawSurface7_Unlock(offscreen, NULL);

    pt.x = 0; pt.y = 0;
    ClientToScreen(hwnd, &pt);
    dst_rc.left = pt.x; dst_rc.top = pt.y;
    dst_rc.right = pt.x + (LONG)CHK_W; dst_rc.bottom = pt.y + (LONG)CHK_H;
    zero_bytes(&fx, (unsigned)sizeof(fx));
    fx.dwSize = (DWORD)sizeof(fx);
    fx.dwFillColor = 0x00102030u;
    hr = IDirectDrawSurface7_Blt(primary, &dst_rc, NULL, NULL,
                                 DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    if (FAILED(hr)) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=ColorFill (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 10u;
        goto cleanup;
    }

    src_rc.left = 0; src_rc.top = 0; src_rc.right = 300; src_rc.bottom = 32;
    dst_rc.left = pt.x + 10; dst_rc.top = pt.y + 10;
    dst_rc.right = pt.x + 310; dst_rc.bottom = pt.y + 42;
    hr = IDirectDrawSurface7_Blt(primary, &dst_rc, offscreen, &src_rc, DDBLT_WAIT, NULL);
    if (FAILED(hr)) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=TiledBlt (hr=0x%08lX)\r\n",
                  (unsigned long)hr);
        out_str(line);
        exit_code = 11u;
        goto cleanup;
    }

    if (!check_surface_px(primary, 2u, 2u, 0x00102030u) ||
        !check_surface_px(primary, 20u, 20u, 0x002288ccu) ||
        !check_surface_px(primary, 280u, 20u, 0x00ee6611u)) {
        out_str("RESULT=FAIL\r\nSTAGE=BltReadback\r\n");
        exit_code = 12u;
        goto cleanup;
    }

    /* Verify hardware source colorkey (SetColorKey/GetColorKey + DDBLT_KEYSRC)
     * and stretched Blt directly on the primary surface with readback. */
    {
        DDCOLORKEY ck, got_ck;
        ck.dwColorSpaceLowValue = 0x002288ccu;
        ck.dwColorSpaceHighValue = 0x002288ccu;
        hr = IDirectDrawSurface7_SetColorKey(offscreen, DDCKEY_SRCBLT, &ck);
        if (FAILED(hr)) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=SetColorKey (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 11u;
            goto cleanup;
        }
        zero_bytes(&got_ck, (unsigned)sizeof(got_ck));
        hr = IDirectDrawSurface7_GetColorKey(offscreen, DDCKEY_SRCBLT, &got_ck);
        if (FAILED(hr) || got_ck.dwColorSpaceLowValue != ck.dwColorSpaceLowValue) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=GetColorKey (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 11u;
            goto cleanup;
        }

        /* 8x8 seam strip (left 4px keyed 0x2288cc, right 4px opaque 0xee6611)
         * stretched 4x to 32x32 with DDBLT_KEYSRC over 0x102030 background. */
        src_rc.left = 252; src_rc.top = 0; src_rc.right = 260; src_rc.bottom = 8;
        dst_rc.left = pt.x + 16; dst_rc.top = pt.y + 64;
        dst_rc.right = pt.x + 48; dst_rc.bottom = pt.y + 96;
        hr = IDirectDrawSurface7_Blt(primary, &dst_rc, offscreen, &src_rc,
                                     DDBLT_KEYSRC | DDBLT_WAIT, NULL);
        if (FAILED(hr)) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=ColorKeyStretchBlt (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 11u;
            goto cleanup;
        }
        if (!check_surface_px(primary, 24u, 80u, 0x00102030u) ||
            !check_surface_px(primary, 40u, 80u, 0x00ee6611u)) {
            out_str("RESULT=FAIL\r\nSTAGE=ColorKeyStretchReadback\r\n");
            exit_code = 12u;
            goto cleanup;
        }

        /* Clear colorkey and verify opaque stretched Blt. */
        hr = IDirectDrawSurface7_SetColorKey(offscreen, DDCKEY_SRCBLT, NULL);
        if (FAILED(hr)) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=ClearColorKey (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 11u;
            goto cleanup;
        }
        dst_rc.left = pt.x + 64; dst_rc.top = pt.y + 64;
        dst_rc.right = pt.x + 96; dst_rc.bottom = pt.y + 96;
        hr = IDirectDrawSurface7_Blt(primary, &dst_rc, offscreen, &src_rc,
                                     DDBLT_WAIT, NULL);
        if (FAILED(hr)) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=StretchBlt (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 11u;
            goto cleanup;
        }
        if (!check_surface_px(primary, 72u, 80u, 0x002288ccu) ||
            !check_surface_px(primary, 88u, 80u, 0x00ee6611u)) {
            out_str("RESULT=FAIL\r\nSTAGE=StretchReadback\r\n");
            exit_code = 12u;
            goto cleanup;
        }
    }
    out_str("DDRAW_TEST=PASS\r\n");

    /* Direct3D 7 HAL pipeline: Clear + 16-bit Z test + untextured & 2x2 textured draw + readback. */
    {
        static const D3DTLVERTEX tri_near[3] = {
            { { 160.0f }, {  60.0f }, { 0.4f }, { 1.0f }, { 0xff22cc44u }, { 0u }, { 0.0f }, { 0.0f } },
            { { 240.0f }, { 200.0f }, { 0.4f }, { 1.0f }, { 0xff22cc44u }, { 0u }, { 0.0f }, { 0.0f } },
            { {  80.0f }, { 200.0f }, { 0.4f }, { 1.0f }, { 0xff22cc44u }, { 0u }, { 0.0f }, { 0.0f } }
        };
        static const D3DTLVERTEX tri_far[3] = {
            { { 160.0f }, {  60.0f }, { 0.8f }, { 1.0f }, { 0xffee2222u }, { 0u }, { 0.0f }, { 0.0f } },
            { { 240.0f }, { 200.0f }, { 0.8f }, { 1.0f }, { 0xffee2222u }, { 0u }, { 0.0f }, { 0.0f } },
            { {  80.0f }, { 200.0f }, { 0.8f }, { 1.0f }, { 0xffee2222u }, { 0u }, { 0.0f }, { 0.0f } }
        };
        static const D3DTLVERTEX tex_quad[6] = {
            { { 16.0f }, { 16.0f }, { 0.5f }, { 1.0f }, { 0xffffffffu }, { 0u }, { 0.0f }, { 0.0f } },
            { { 80.0f }, { 16.0f }, { 0.5f }, { 1.0f }, { 0xffffffffu }, { 0u }, { 1.0f }, { 0.0f } },
            { { 80.0f }, { 80.0f }, { 0.5f }, { 1.0f }, { 0xffffffffu }, { 0u }, { 1.0f }, { 1.0f } },
            { { 16.0f }, { 16.0f }, { 0.5f }, { 1.0f }, { 0xffffffffu }, { 0u }, { 0.0f }, { 0.0f } },
            { { 80.0f }, { 80.0f }, { 0.5f }, { 1.0f }, { 0xffffffffu }, { 0u }, { 1.0f }, { 1.0f } },
            { { 16.0f }, { 80.0f }, { 0.5f }, { 1.0f }, { 0xffffffffu }, { 0u }, { 0.0f }, { 1.0f } }
        };
        D3DRECT cr;

        zero_bytes(&ddsd, (unsigned)sizeof(ddsd));
        ddsd.dwSize = (DWORD)sizeof(ddsd);
        ddsd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        ddsd.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
        ddsd.dwWidth = 2u;
        ddsd.dwHeight = 2u;
        hr = IDirectDraw7_CreateSurface(dd, &ddsd, &tex, NULL);
        if (FAILED(hr) || !tex) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=D3D7CreateTexture (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 13u;
            goto cleanup;
        }

        zero_bytes(&ddsd, (unsigned)sizeof(ddsd));
        ddsd.dwSize = (DWORD)sizeof(ddsd);
        if (FAILED(IDirectDrawSurface7_Lock(tex, NULL, &ddsd, DDLOCK_WRITEONLY | DDLOCK_WAIT, NULL)) ||
            !ddsd.lpSurface || ddsd.ddpfPixelFormat.dwRGBBitCount != 32u) {
            out_str("RESULT=FAIL\r\nSTAGE=D3D7LockTexture\r\n");
            exit_code = 13u;
            goto cleanup;
        }
        {
            DWORD *row0 = (DWORD *)ddsd.lpSurface;
            DWORD *row1 = (DWORD *)((BYTE *)ddsd.lpSurface + (DWORD)ddsd.lPitch);
            row0[0] = 0x00ee2222u;
            row0[1] = 0x0022ee22u;
            row1[0] = 0x002244eeu;
            row1[1] = 0x00eeee22u;
        }
        IDirectDrawSurface7_Unlock(tex, NULL);

        hr = IDirect3D7_CreateDevice(d3d, &k_iid_hal, primary, &d3ddev);
        if (FAILED(hr) || !d3ddev) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=D3D7CreateDevice (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 13u;
            goto cleanup;
        }

        zero_bytes(&dev_caps, (unsigned)sizeof(dev_caps));
        hr = IDirect3DDevice7_GetCaps(d3ddev, &dev_caps);
        if (FAILED(hr) || !guid_eq(&dev_caps.deviceGUID, &k_iid_hal) ||
            (dev_caps.dwDevCaps & (D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_DRAWPRIMTLVERTEX)) !=
                (D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_DRAWPRIMTLVERTEX)) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=D3D7GetCaps (hr=0x%08lX caps=0x%08lX)\r\n",
                      (unsigned long)hr, (unsigned long)dev_caps.dwDevCaps);
            out_str(line);
            exit_code = 13u;
            goto cleanup;
        }

        hr = IDirect3DDevice7_GetRenderTarget(d3ddev, &rt);
        if (FAILED(hr) || rt != primary) {
            out_str("RESULT=FAIL\r\nSTAGE=D3D7GetRenderTarget\r\n");
            exit_code = 13u;
            goto cleanup;
        }
        IDirectDrawSurface7_Release(rt);
        rt = NULL;

        cr.x1 = 0; cr.y1 = 0; cr.x2 = (LONG)CHK_W; cr.y2 = (LONG)CHK_H;
        {
            const char *d3d_step = NULL;
            int in_scene = 0;
#define D3D_DO(step_name, call) do { \
    hr = (call); \
    if (FAILED(hr)) { d3d_step = (step_name); goto d3d_draw_fail; } \
} while (0)
            D3D_DO("Clear", IDirect3DDevice7_Clear(d3ddev, 1u, &cr,
                                                   D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                                                   0xff081020u, 1.0f, 0u));
            D3D_DO("RS_ZEnable", IDirect3DDevice7_SetRenderState(d3ddev, D3DRENDERSTATE_ZENABLE, D3DZB_TRUE));
            D3D_DO("RS_ZWrite", IDirect3DDevice7_SetRenderState(d3ddev, D3DRENDERSTATE_ZWRITEENABLE, TRUE));
            D3D_DO("RS_ZFunc", IDirect3DDevice7_SetRenderState(d3ddev, D3DRENDERSTATE_ZFUNC, D3DCMP_LESS));
            D3D_DO("BeginScene", IDirect3DDevice7_BeginScene(d3ddev));
            in_scene = 1;
            D3D_DO("DrawNear", IDirect3DDevice7_DrawPrimitive(d3ddev, D3DPT_TRIANGLELIST,
                                                              D3DFVF_TLVERTEX, (LPVOID)(ULONG_PTR)tri_near, 3u, 0u));
            D3D_DO("DrawFar", IDirect3DDevice7_DrawPrimitive(d3ddev, D3DPT_TRIANGLELIST,
                                                             D3DFVF_TLVERTEX, (LPVOID)(ULONG_PTR)tri_far, 3u, 0u));
            D3D_DO("TSS_Mag", IDirect3DDevice7_SetTextureStageState(d3ddev, 0u, D3DTSS_MAGFILTER, D3DTFG_POINT));
            D3D_DO("TSS_Min", IDirect3DDevice7_SetTextureStageState(d3ddev, 0u, D3DTSS_MINFILTER, D3DTFN_POINT));
            D3D_DO("TSS_AddrU", IDirect3DDevice7_SetTextureStageState(d3ddev, 0u, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP));
            D3D_DO("TSS_AddrV", IDirect3DDevice7_SetTextureStageState(d3ddev, 0u, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP));
            D3D_DO("TSS_ColorOp", IDirect3DDevice7_SetTextureStageState(d3ddev, 0u, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
            D3D_DO("TSS_ColorArg1", IDirect3DDevice7_SetTextureStageState(d3ddev, 0u, D3DTSS_COLORARG1, D3DTA_TEXTURE));
            D3D_DO("SetTexture", IDirect3DDevice7_SetTexture(d3ddev, 0u, tex));
            D3D_DO("DrawTex", IDirect3DDevice7_DrawPrimitive(d3ddev, D3DPT_TRIANGLELIST,
                                                             D3DFVF_TLVERTEX, (LPVOID)(ULONG_PTR)tex_quad, 6u, 0u));
            D3D_DO("ClearTexture", IDirect3DDevice7_SetTexture(d3ddev, 0u, NULL));
            in_scene = 0;
            D3D_DO("EndScene", IDirect3DDevice7_EndScene(d3ddev));
#undef D3D_DO
            if (0) {
d3d_draw_fail:
                if (in_scene)
                    (void)IDirect3DDevice7_EndScene(d3ddev);
                wsprintfA(line, "RESULT=FAIL\r\nSTAGE=D3D7Draw:%s (hr=0x%08lX)\r\n",
                          d3d_step ? d3d_step : "unknown", (unsigned long)hr);
                out_str(line);
                exit_code = 14u;
                goto cleanup;
            }
        }
        if (!check_surface_px(primary, 10u, 10u, 0x00081020u) ||
            !check_surface_px(primary, 160u, 150u, 0x0022cc44u) ||
            !check_surface_px(primary, 36u, 28u, 0x00ee2222u) ||
            !check_surface_px(primary, 64u, 32u, 0x0022ee22u) ||
            !check_surface_px(primary, 32u, 64u, 0x002244eeu) ||
            !check_surface_px(primary, 60u, 68u, 0x00eeee22u)) {
            out_str("RESULT=FAIL\r\nSTAGE=D3D7Readback\r\n");
            exit_code = 15u;
            goto cleanup;
        }
        out_str("D3D7_TEST=PASS\r\n");

        /* Release D3D7 device and verify clean G9R1 session handoff back to 2D primary. */
        IDirect3DDevice7_Release(d3ddev);
        d3ddev = NULL;
        IDirectDrawSurface7_Release(tex);
        tex = NULL;

        zero_bytes(&fx, (unsigned)sizeof(fx));
        fx.dwSize = (DWORD)sizeof(fx);
        fx.dwFillColor = 0x00336699u;
        hr = IDirectDrawSurface7_Blt(primary, NULL, NULL, NULL,
                                     DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        if (FAILED(hr) || !check_surface_px(primary, 160u, 150u, 0x00336699u)) {
            wsprintfA(line, "RESULT=FAIL\r\nSTAGE=D3D7Handoff2D (hr=0x%08lX)\r\n",
                      (unsigned long)hr);
            out_str(line);
            exit_code = 16u;
            goto cleanup;
        }
        out_str("HANDOFF_TEST=PASS\r\n");
    }

    out_str("RESULT=PASS\r\n");

cleanup:
    if (rt) IDirectDrawSurface7_Release(rt);
    if (d3ddev) IDirect3DDevice7_Release(d3ddev);
    if (tex) IDirectDrawSurface7_Release(tex);
    if (d3d) IDirect3D7_Release(d3d);
    if (offscreen) IDirectDrawSurface7_Release(offscreen);
    if (clipper) IDirectDrawClipper_Release(clipper);
    if (primary) IDirectDrawSurface7_Release(primary);
    if (dd) IDirectDraw7_Release(dd);
    if (hwnd) {
        DestroyWindow(hwnd);
        pump_messages(NULL);
    }
    if (class_reg)
        UnregisterClassA("GlassXPDDChkWnd", hinst);
    ExitProcess(exit_code);
}
