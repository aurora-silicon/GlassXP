/* GlassXP NT5 OpenGL 1.1 / WGL adapter (Windows 2000 Pro SP4 / XP Pro SP3 x86).
 *
 * Wraps the local graphics core core/gl/g9xgl.c, adapting NT 5.0 / NT 5.1
 * WGL, pixel-format, present, export-parity, and DLL teardown behavior:
 *   - Per-HWND (for window DCs) and per-HDC (for memory DCs) pixel-format table
 *     guarded by a CRITICAL_SECTION, with automatic pruning of destroyed windows
 *     and freed DCs so non-CS_OWNDC windows and win32k DC handle reuse work.
 *   - Two canonical RGBA 24-bit color / 16-bit depth pixel formats:
 *       1: double-buffered (PFD_DOUBLEBUFFER)
 *       2: single-buffered (e.g. PFD_DRAW_TO_BITMAP DIBSection)
 *     honoring optional ppfd == NULL in wglSetPixelFormat and enforcing NT5's
 *     one-format-per-window rule (idempotent on identical format).
 *   - Win32-compliant wglMakeCurrent(any_hdc, NULL) unbind with GPU flush.
 *   - wglSwapBuffers(hdc) supporting same-HWND / post-unbind presentation.
 *   - No circular imports of GDI32 pixel-format or swap functions. The DLL
 *     export list excludes unsupported metafile and debug functions.
 *   - Clean explicit FreeLibrary (DLL_PROCESS_DETACH, reserved == NULL)
 *     teardown and loader-lock-safe process exit (reserved != NULL).
 *   - GlassXP product strings (GL_VENDOR / GL_VERSION) while preserving live
 *     hardware GL_RENDERER from GXPGPU.DLL (g9_renderer()).
 */
#define _GDI32_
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
#include <GL/gl.h>

#ifndef ERROR_INVALID_PIXEL_FORMAT
#define ERROR_INVALID_PIXEL_FORMAT 2000u
#endif

/* Internal no-op pixel-format query stubs used strictly while compiling the
 * included read-only g9xgl.c body. Eliminates circular GDI32!GetPixelFormat
 * and GDI32!DescribePixelFormat imports in both OPENGL32.DLL and G9XGL.DLL
 * without colliding with sibling compat/compat_wgl.c. */
static int gl_nt5_nop_get_pf(HDC hdc) {
    (void)hdc;
    return 0;
}

static int gl_nt5_nop_desc_pf(HDC hdc, int iPixelFormat, UINT nBytes,
                              LPPIXELFORMATDESCRIPTOR ppfd) {
    (void)hdc;
    (void)iPixelFormat;
    (void)nBytes;
    (void)ppfd;
    SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
}

/* Remap only the WGL/lifecycle/string entrypoints adapted for NT5 below. */
#define GetPixelFormat           gl_nt5_nop_get_pf
#define DescribePixelFormat      gl_nt5_nop_desc_pf
#define wglChoosePixelFormat     g9x_raw_wglChoosePixelFormat
#define wglDescribePixelFormat   g9x_raw_wglDescribePixelFormat
#define wglGetPixelFormat        g9x_raw_wglGetPixelFormat
#define wglSetPixelFormat        g9x_raw_wglSetPixelFormat
#define wglCreateContext         g9x_raw_wglCreateContext
#define wglDeleteContext         g9x_raw_wglDeleteContext
#define wglMakeCurrent           g9x_raw_wglMakeCurrent
#define wglSwapBuffers           g9x_raw_wglSwapBuffers
#define glGetString              g9x_raw_glGetString
#define DllMainCRTStartup        g9x_raw_DllMainCRTStartup

#include "g9xgl.c"

#undef DllMainCRTStartup
#undef glGetString
#undef wglSwapBuffers
#undef wglMakeCurrent
#undef wglDeleteContext
#undef wglCreateContext
#undef wglSetPixelFormat
#undef wglGetPixelFormat
#undef wglDescribePixelFormat
#undef wglChoosePixelFormat
#undef DescribePixelFormat
#undef GetPixelFormat

/* =========================================================================
 * NT 5.0 / NT 5.1 Pixel-Format Registry (per-HWND / per-HDC)
 * ========================================================================= */

#define NT5_PF_SLOTS 64u
#define NT5_PF_COUNT 2

typedef struct {
    int  used;
    int  is_hwnd;
    HWND hwnd;
    HDC  hdc;
    int  pf;
    int  dbl;
} Nt5PfEntry;

static CRITICAL_SECTION g_nt5_pf_lock;
static int g_nt5_pf_lock_ready;
static Nt5PfEntry g_nt5_pf[NT5_PF_SLOTS];
static unsigned g_nt5_pf_evict;
static HWND g_nt5_ctx_hwnd;

static void nt5_pf_lock_enter(void) {
    if (g_nt5_pf_lock_ready)
        EnterCriticalSection(&g_nt5_pf_lock);
}

static void nt5_pf_lock_leave(void) {
    if (g_nt5_pf_lock_ready)
        LeaveCriticalSection(&g_nt5_pf_lock);
}

static void nt5_pf_reset_locked(void) {
    zero_bytes(g_nt5_pf, (unsigned)sizeof(g_nt5_pf));
    g_nt5_pf_evict = 0u;
}

static void nt5_pf_prune_locked(void) {
    unsigned i;
    for (i = 0u; i < NT5_PF_SLOTS; ++i) {
        if (!g_nt5_pf[i].used)
            continue;
        if (g_nt5_pf[i].is_hwnd) {
            if (!IsWindow(g_nt5_pf[i].hwnd))
                zero_bytes(&g_nt5_pf[i], (unsigned)sizeof(g_nt5_pf[i]));
        } else {
            if (GetObjectType(g_nt5_pf[i].hdc) == 0u ||
                WindowFromDC(g_nt5_pf[i].hdc) != NULL) {
                zero_bytes(&g_nt5_pf[i], (unsigned)sizeof(g_nt5_pf[i]));
            }
        }
    }
}

static Nt5PfEntry *nt5_pf_find_locked(HDC hdc, HWND hwnd) {
    unsigned i;
    for (i = 0u; i < NT5_PF_SLOTS; ++i) {
        if (!g_nt5_pf[i].used)
            continue;
        if (hwnd != NULL) {
            if (g_nt5_pf[i].is_hwnd && g_nt5_pf[i].hwnd == hwnd)
                return &g_nt5_pf[i];
        } else {
            if (!g_nt5_pf[i].is_hwnd && g_nt5_pf[i].hdc == hdc)
                return &g_nt5_pf[i];
        }
    }
    return NULL;
}

static int nt5_pf_lookup(HDC hdc, int *out_dbl) {
    HWND hwnd;
    Nt5PfEntry *e;
    int pf = 0;
    int dbl = 0;

    if (!hdc || GetObjectType(hdc) == 0u)
        return 0;
    hwnd = WindowFromDC(hdc);

    nt5_pf_lock_enter();
    nt5_pf_prune_locked();
    e = nt5_pf_find_locked(hdc, hwnd);
    if (e != NULL) {
        pf = e->pf;
        dbl = e->dbl;
    }
    nt5_pf_lock_leave();

    if (out_dbl)
        *out_dbl = dbl;
    return pf;
}

static void nt5_fill_pfd(LPPIXELFORMATDESCRIPTOR ppfd, int pf) {
    zero_bytes(ppfd, (unsigned)sizeof(*ppfd));
    ppfd->nSize = (WORD)sizeof(PIXELFORMATDESCRIPTOR);
    ppfd->nVersion = 1;
    ppfd->dwFlags = PFD_DRAW_TO_WINDOW | PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL;
    if (pf == 1)
        ppfd->dwFlags |= PFD_DOUBLEBUFFER;
    ppfd->iPixelType = PFD_TYPE_RGBA;
    ppfd->cColorBits = 24;
    ppfd->cRedBits = 8;
    ppfd->cRedShift = 16;
    ppfd->cGreenBits = 8;
    ppfd->cGreenShift = 8;
    ppfd->cBlueBits = 8;
    ppfd->cBlueShift = 0;
    ppfd->cAlphaBits = 0;
    ppfd->cDepthBits = 16;
    ppfd->cStencilBits = 0;
    ppfd->iLayerType = PFD_MAIN_PLANE;
}

/* =========================================================================
 * NT5 WGL Pixel-Format, Context & Presentation Exports
 * ========================================================================= */

int WINAPI wglChoosePixelFormat(HDC hdc, CONST PIXELFORMATDESCRIPTOR *ppfd) {
    if (!hdc || GetObjectType(hdc) == 0u) {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    if (!ppfd || ppfd->nSize < sizeof(PIXELFORMATDESCRIPTOR)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (ppfd->iPixelType != PFD_TYPE_RGBA) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return 0;
    }
    return ((ppfd->dwFlags & PFD_DOUBLEBUFFER) != 0u) ? 1 : 2;
}

int WINAPI wglDescribePixelFormat(HDC hdc, int iPixelFormat, UINT nBytes,
                                  LPPIXELFORMATDESCRIPTOR ppfd) {
    if (!hdc || GetObjectType(hdc) == 0u) {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    if (ppfd != NULL) {
        if (nBytes < sizeof(PIXELFORMATDESCRIPTOR) ||
            iPixelFormat < 1 || iPixelFormat > NT5_PF_COUNT) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return 0;
        }
        nt5_fill_pfd(ppfd, iPixelFormat);
    }
    return NT5_PF_COUNT;
}

int WINAPI wglGetPixelFormat(HDC hdc) {
    if (!hdc || GetObjectType(hdc) == 0u) {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    return nt5_pf_lookup(hdc, NULL);
}

BOOL WINAPI wglSetPixelFormat(HDC hdc, int iPixelFormat,
                              CONST PIXELFORMATDESCRIPTOR *ppfd) {
    HWND hwnd;
    Nt5PfEntry *e;
    unsigned i;
    int dbl;

    (void)ppfd;
    if (!hdc || GetObjectType(hdc) == 0u) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (iPixelFormat < 1 || iPixelFormat > NT5_PF_COUNT) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    dbl = (iPixelFormat == 1) ? 1 : 0;
    hwnd = WindowFromDC(hdc);

    nt5_pf_lock_enter();
    nt5_pf_prune_locked();
    e = nt5_pf_find_locked(hdc, hwnd);
    if (e != NULL) {
        if (hwnd != NULL && e->pf != iPixelFormat) {
            nt5_pf_lock_leave();
            SetLastError(ERROR_INVALID_PIXEL_FORMAT);
            return FALSE;
        }
        e->pf = iPixelFormat;
        e->dbl = dbl;
        nt5_pf_lock_leave();
        return TRUE;
    }

    for (i = 0u; i < NT5_PF_SLOTS; ++i) {
        if (!g_nt5_pf[i].used) {
            e = &g_nt5_pf[i];
            break;
        }
    }
    if (e == NULL) {
        e = &g_nt5_pf[g_nt5_pf_evict % NT5_PF_SLOTS];
        g_nt5_pf_evict = (g_nt5_pf_evict + 1u) % NT5_PF_SLOTS;
    }
    e->used = 1;
    e->is_hwnd = (hwnd != NULL) ? 1 : 0;
    e->hwnd = hwnd;
    e->hdc = (hwnd == NULL) ? hdc : NULL;
    e->pf = iPixelFormat;
    e->dbl = dbl;
    nt5_pf_lock_leave();
    return TRUE;
}

HGLRC WINAPI wglCreateContext(HDC hdc) {
    unsigned w = 0u, h = 0u;
    int dbl = 0;

    if (!hdc || GetObjectType(hdc) == 0u) {
        SetLastError(ERROR_INVALID_HANDLE);
        return NULL;
    }
    if (g_ctx.allocated) {
        SetLastError(ERROR_BUSY);
        return NULL;
    }
    if (!query_hdc_size(hdc, &w, &h)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    (void)nt5_pf_lookup(hdc, &dbl);
    if (!g9_begin(w, h)) {
        SetLastError(ERROR_GEN_FAILURE);
        return NULL;
    }

    init_context_state(&g_ctx, w, h, hdc, 0, dbl);
    g_nt5_ctx_hwnd = WindowFromDC(hdc);
    return (HGLRC)&g_ctx;
}

BOOL WINAPI wglDeleteContext(HGLRC hglrc) {
    if (hglrc != (HGLRC)&g_ctx || !g_ctx.allocated) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (g_ctx.owner_thread != GetCurrentThreadId()) {
        SetLastError(ERROR_BUSY);
        return FALSE;
    }
    if (g_current == &g_ctx)
        g_current = NULL;
    free_all_textures(&g_ctx);
    dlist_free_all();
    g9_end();
    zero_bytes(&g_ctx, (unsigned)sizeof(g_ctx));
    g_nt5_ctx_hwnd = NULL;
    return TRUE;
}

BOOL WINAPI wglMakeCurrent(HDC hdc, HGLRC hglrc) {
    if (hglrc == NULL) {
        /* Per Win32 WGL spec, hdc is ignored when hglrc is NULL. */
        if (g_current && g_current->owner_thread == GetCurrentThreadId()) {
            (void)g9_flush();
            g_current = NULL;
        }
        return TRUE;
    }
    if (hglrc != (HGLRC)&g_ctx || !g_ctx.allocated) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (g_ctx.owner_thread != GetCurrentThreadId()) {
        SetLastError(ERROR_BUSY);
        return FALSE;
    }
    if (!g_ctx.offscreen) {
        if (!hdc || GetObjectType(hdc) == 0u) {
            SetLastError(ERROR_INVALID_HANDLE);
            return FALSE;
        }
        g_ctx.hdc = hdc;
        g_nt5_ctx_hwnd = WindowFromDC(hdc);
    } else {
        g_ctx.hdc = hdc;
        g_nt5_ctx_hwnd = (hdc && GetObjectType(hdc) != 0u) ? WindowFromDC(hdc) : NULL;
    }
    g_current = &g_ctx;
    return TRUE;
}

BOOL WINAPI wglSwapBuffers(HDC hdc) {
    G9GlContext *ctx;

    if (!hdc || GetObjectType(hdc) == 0u) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    ctx = active_ctx();
    if (!ctx && g_ctx.allocated && g_ctx.owner_thread == GetCurrentThreadId()) {
        HWND hwnd = WindowFromDC(hdc);
        if (g_ctx.offscreen || hdc == g_ctx.hdc ||
            (g_nt5_ctx_hwnd != NULL && hwnd == g_nt5_ctx_hwnd)) {
            ctx = &g_ctx;
        }
    }
    if (!ctx) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return FALSE;
    }
    return g9_present((void *)hdc, 0, 0) ? TRUE : FALSE;
}

const GLubyte *APIENTRY glGetString(GLenum name) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return NULL;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return NULL;
    }
    switch (name) {
    case GL_VENDOR:
        return (const GLubyte *)"GlassXP";
    case GL_RENDERER:
        return (const GLubyte *)g9_renderer();
    case GL_VERSION:
        return (const GLubyte *)"1.1 GlassXP-Subset";
    case GL_EXTENSIONS:
        return g9x_raw_glGetString(GL_EXTENSIONS);
    default:
        set_error(ctx, GL_INVALID_ENUM);
        return NULL;
    }
}

/* =========================================================================
 * Unsupported NT5 metafile and debug entry points (not exported)
 * ========================================================================= */

BOOL WINAPI GlmfBeginGlsBlock(HDC hdc) {
    (void)hdc;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI GlmfCloseMetaFile(HDC hdc) {
    (void)hdc;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI GlmfEndGlsBlock(HDC hdc) {
    (void)hdc;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI GlmfEndPlayback(HDC hdc) {
    (void)hdc;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI GlmfInitPlayback(HDC hdc, const void *pemh, const RECT *prclDest) {
    (void)hdc;
    (void)pemh;
    (void)prclDest;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI GlmfPlayGlsRecord(HDC hdc, DWORD cb, const BYTE *pb,
                              const RECT *prclBounds) {
    (void)hdc;
    (void)cb;
    (void)pb;
    (void)prclBounds;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

DWORD WINAPI glDebugEntry(DWORD arg1, DWORD arg2) {
    (void)arg1;
    (void)arg2;
    return 0u;
}

/* =========================================================================
 * NT5 Freestanding DLL Entrypoint
 * ========================================================================= */

#ifdef GL_NT5_DLLMAIN_NAME
BOOL WINAPI GL_NT5_DLLMAIN_NAME(HINSTANCE module, DWORD reason, LPVOID reserved)
#else
BOOL WINAPI DllMainCRTStartup(HINSTANCE module, DWORD reason, LPVOID reserved)
#endif
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_data_anchor ^= 1u;
        nt5_pf_reset_locked();
        g_nt5_ctx_hwnd = NULL;
        InitializeCriticalSection(&g_nt5_pf_lock);
        g_nt5_pf_lock_ready = 1;
        DisableThreadLibraryCalls(module);
    } else if (reason == DLL_PROCESS_DETACH) {
        /* Explicit FreeLibrary: tear down state and client memory cleanly.
         * On process exit (reserved != NULL), avoid loader-lock calls and
         * let NT kernel handle closure invoke GxpGpuClose(). */
        if (reserved == NULL) {
            nt5_pf_lock_enter();
            nt5_pf_reset_locked();
            nt5_pf_lock_leave();
            if (g_nt5_pf_lock_ready) {
                g_nt5_pf_lock_ready = 0;
                DeleteCriticalSection(&g_nt5_pf_lock);
            }
            if (g_ctx.allocated) {
                g_current = NULL;
                free_all_textures(&g_ctx);
                dlist_free_all();
                if (g_ctx.owner_thread == GetCurrentThreadId())
                    g9_end();
                zero_bytes(&g_ctx, (unsigned)sizeof(g_ctx));
                g_nt5_ctx_hwnd = NULL;
            }
        }
    }
    return TRUE;
}
