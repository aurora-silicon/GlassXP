/* OpenGL 1.1 pixel readback conformance backend.
 * Dynamically loads opengl32.dll so app-local converters and stock NT5
 * Microsoft GDI Generic / ICD implementations are cleanly discriminated.
 */
#include "gxpdraw.h"
#include <GL/gl.h>

typedef HGLRC (WINAPI *PFN_wglCreateContext)(HDC);
typedef BOOL  (WINAPI *PFN_wglMakeCurrent)(HDC, HGLRC);
typedef BOOL  (WINAPI *PFN_wglDeleteContext)(HGLRC);
typedef HGLRC (WINAPI *PFN_wglGetCurrentContext)(void);
typedef HDC   (WINAPI *PFN_wglGetCurrentDC)(void);
typedef int   (WINAPI *PFN_wglChoosePixelFormat)(HDC, const PIXELFORMATDESCRIPTOR *);
typedef int   (WINAPI *PFN_wglDescribePixelFormat)(HDC, int, UINT, LPPIXELFORMATDESCRIPTOR);
typedef int   (WINAPI *PFN_wglGetPixelFormat)(HDC);
typedef BOOL  (WINAPI *PFN_wglSetPixelFormat)(HDC, int, const PIXELFORMATDESCRIPTOR *);
typedef BOOL  (WINAPI *PFN_wglSwapBuffers)(HDC);

typedef void  (APIENTRY *PFN_glViewport)(GLint, GLint, GLsizei, GLsizei);
typedef void  (APIENTRY *PFN_glMatrixMode)(GLenum);
typedef void  (APIENTRY *PFN_glLoadIdentity)(void);
typedef void  (APIENTRY *PFN_glOrtho)(GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble);
typedef void  (APIENTRY *PFN_glClearColor)(GLclampf, GLclampf, GLclampf, GLclampf);
typedef void  (APIENTRY *PFN_glClearDepth)(GLclampd);
typedef void  (APIENTRY *PFN_glClear)(GLbitfield);
typedef void  (APIENTRY *PFN_glEnable)(GLenum);
typedef void  (APIENTRY *PFN_glDisable)(GLenum);
typedef void  (APIENTRY *PFN_glDepthFunc)(GLenum);
typedef void  (APIENTRY *PFN_glDepthMask)(GLboolean);
typedef void  (APIENTRY *PFN_glAlphaFunc)(GLenum, GLclampf);
typedef void  (APIENTRY *PFN_glBlendFunc)(GLenum, GLenum);
typedef void  (APIENTRY *PFN_glShadeModel)(GLenum);
typedef void  (APIENTRY *PFN_glBegin)(GLenum);
typedef void  (APIENTRY *PFN_glEnd)(void);
typedef void  (APIENTRY *PFN_glColor4ub)(GLubyte, GLubyte, GLubyte, GLubyte);
typedef void  (APIENTRY *PFN_glTexCoord2f)(GLfloat, GLfloat);
typedef void  (APIENTRY *PFN_glVertex3f)(GLfloat, GLfloat, GLfloat);
typedef void  (APIENTRY *PFN_glGenTextures)(GLsizei, GLuint *);
typedef void  (APIENTRY *PFN_glBindTexture)(GLenum, GLuint);
typedef void  (APIENTRY *PFN_glDeleteTextures)(GLsizei, const GLuint *);
typedef void  (APIENTRY *PFN_glTexParameteri)(GLenum, GLenum, GLint);
typedef void  (APIENTRY *PFN_glTexEnvi)(GLenum, GLenum, GLint);
typedef void  (APIENTRY *PFN_glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei,
                                           GLint, GLenum, GLenum, const GLvoid *);
typedef void  (APIENTRY *PFN_glPixelStorei)(GLenum, GLint);
typedef void  (APIENTRY *PFN_glReadBuffer)(GLenum);
typedef void  (APIENTRY *PFN_glReadPixels)(GLint, GLint, GLsizei, GLsizei,
                                           GLenum, GLenum, GLvoid *);
typedef void  (APIENTRY *PFN_glFinish)(void);
typedef GLenum (APIENTRY *PFN_glGetError)(void);
typedef const GLubyte *(APIENTRY *PFN_glGetString)(GLenum);
typedef void  (APIENTRY *PFN_glGetIntegerv)(GLenum, GLint *);

typedef struct {
    PFN_wglCreateContext       wglCreateContext;
    PFN_wglMakeCurrent         wglMakeCurrent;
    PFN_wglDeleteContext       wglDeleteContext;
    PFN_wglGetCurrentContext   wglGetCurrentContext;
    PFN_wglGetCurrentDC        wglGetCurrentDC;
    PFN_wglChoosePixelFormat   wglChoosePixelFormat;
    PFN_wglDescribePixelFormat wglDescribePixelFormat;
    PFN_wglGetPixelFormat      wglGetPixelFormat;
    PFN_wglSetPixelFormat      wglSetPixelFormat;
    PFN_wglSwapBuffers         wglSwapBuffers;

    PFN_glViewport       glViewport;
    PFN_glMatrixMode     glMatrixMode;
    PFN_glLoadIdentity   glLoadIdentity;
    PFN_glOrtho          glOrtho;
    PFN_glClearColor     glClearColor;
    PFN_glClearDepth     glClearDepth;
    PFN_glClear          glClear;
    PFN_glEnable         glEnable;
    PFN_glDisable        glDisable;
    PFN_glDepthFunc      glDepthFunc;
    PFN_glDepthMask      glDepthMask;
    PFN_glAlphaFunc      glAlphaFunc;
    PFN_glBlendFunc      glBlendFunc;
    PFN_glShadeModel     glShadeModel;
    PFN_glBegin          glBegin;
    PFN_glEnd            glEnd;
    PFN_glColor4ub       glColor4ub;
    PFN_glTexCoord2f     glTexCoord2f;
    PFN_glVertex3f       glVertex3f;
    PFN_glGenTextures    glGenTextures;
    PFN_glBindTexture    glBindTexture;
    PFN_glDeleteTextures glDeleteTextures;
    PFN_glTexParameteri  glTexParameteri;
    PFN_glTexEnvi        glTexEnvi;
    PFN_glTexImage2D     glTexImage2D;
    PFN_glPixelStorei    glPixelStorei;
    PFN_glReadBuffer     glReadBuffer;
    PFN_glReadPixels     glReadPixels;
    PFN_glFinish         glFinish;
    PFN_glGetError       glGetError;
    PFN_glGetString      glGetString;
    PFN_glGetIntegerv    glGetIntegerv;
} GlProcs;

static void *gl_sym(HMODULE hm, const char *name) {
    union {
        FARPROC fp;
        void *vp;
    } u;
    u.fp = GetProcAddress(hm, name);
    return u.vp;
}

#define LOAD_REQ(p, hm, fn) do { \
    (p)->fn = (PFN_##fn)gl_sym((hm), #fn); \
    if (!(p)->fn) return 0; \
} while (0)

#define LOAD_OPT(p, hm, fn) do { \
    (p)->fn = (PFN_##fn)gl_sym((hm), #fn); \
} while (0)

static int load_gl_procs(HMODULE hm, GlProcs *p) {
    memset(p, 0, sizeof(*p));
    LOAD_REQ(p, hm, wglCreateContext);
    LOAD_REQ(p, hm, wglMakeCurrent);
    LOAD_REQ(p, hm, wglDeleteContext);
    LOAD_OPT(p, hm, wglGetCurrentContext);
    LOAD_OPT(p, hm, wglGetCurrentDC);
    LOAD_OPT(p, hm, wglChoosePixelFormat);
    LOAD_OPT(p, hm, wglDescribePixelFormat);
    LOAD_OPT(p, hm, wglGetPixelFormat);
    LOAD_OPT(p, hm, wglSetPixelFormat);
    LOAD_OPT(p, hm, wglSwapBuffers);

    LOAD_REQ(p, hm, glViewport);
    LOAD_REQ(p, hm, glMatrixMode);
    LOAD_REQ(p, hm, glLoadIdentity);
    LOAD_REQ(p, hm, glOrtho);
    LOAD_REQ(p, hm, glClearColor);
    LOAD_REQ(p, hm, glClearDepth);
    LOAD_REQ(p, hm, glClear);
    LOAD_REQ(p, hm, glEnable);
    LOAD_REQ(p, hm, glDisable);
    LOAD_REQ(p, hm, glDepthFunc);
    LOAD_REQ(p, hm, glDepthMask);
    LOAD_REQ(p, hm, glAlphaFunc);
    LOAD_REQ(p, hm, glBlendFunc);
    LOAD_REQ(p, hm, glShadeModel);
    LOAD_REQ(p, hm, glBegin);
    LOAD_REQ(p, hm, glEnd);
    LOAD_REQ(p, hm, glColor4ub);
    LOAD_REQ(p, hm, glTexCoord2f);
    LOAD_REQ(p, hm, glVertex3f);
    LOAD_REQ(p, hm, glGenTextures);
    LOAD_REQ(p, hm, glBindTexture);
    LOAD_REQ(p, hm, glDeleteTextures);
    LOAD_REQ(p, hm, glTexParameteri);
    LOAD_REQ(p, hm, glTexEnvi);
    LOAD_REQ(p, hm, glTexImage2D);
    LOAD_REQ(p, hm, glPixelStorei);
    LOAD_REQ(p, hm, glReadBuffer);
    LOAD_REQ(p, hm, glReadPixels);
    LOAD_REQ(p, hm, glFinish);
    LOAD_REQ(p, hm, glGetError);
    LOAD_REQ(p, hm, glGetString);
    LOAD_REQ(p, hm, glGetIntegerv);
    return 1;
}

static void gl_draw_quad(const GlProcs *gl, float x0, float y0, float x1, float y1,
                         float z, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    gl->glBegin(GL_TRIANGLES);
    gl->glColor4ub(r, g, b, a);
    gl->glVertex3f(x0, y0, -z);
    gl->glVertex3f(x1, y0, -z);
    gl->glVertex3f(x1, y1, -z);
    gl->glVertex3f(x0, y0, -z);
    gl->glVertex3f(x1, y1, -z);
    gl->glVertex3f(x0, y1, -z);
    gl->glEnd();
}

static int pick_pixel_format(const GlProcs *gl, HDC hdc, int prefer_wgl,
                             PIXELFORMATDESCRIPTOR *actual_pfd, int *used_wgl) {
    static const struct {
        DWORD flags;
        BYTE color_bits;
        BYTE depth_bits;
    } attempts[] = {
        { PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, 24, 24 },
        { PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, 16, 16 },
        { PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL,                    24, 16 },
        { PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL,                    16, 16 }
    };

    int can_wgl = (gl->wglChoosePixelFormat && gl->wglDescribePixelFormat &&
                   gl->wglSetPixelFormat);

    /* When an app-local opengl32.dll exports its own wgl* pixel-format APIs,
     * never fall back to GDI32 pixel-format calls: doing so on NT5 pins
     * opengl32.dll inside GDI32 (blocking clean FreeLibrary teardown) or
     * mixes system opengl32.dll with app-local wglCreateContext. */
    int max_passes = (prefer_wgl && can_wgl) ? 1 : (can_wgl ? 2 : 1);

    for (int pass = 0; pass < max_passes; ++pass) {
        int try_wgl = (pass == 0) ? (prefer_wgl && can_wgl) : 1;
        for (size_t i = 0; i < sizeof(attempts) / sizeof(attempts[0]); ++i) {
            PIXELFORMATDESCRIPTOR req;
            memset(&req, 0, sizeof(req));
            req.nSize = sizeof(req);
            req.nVersion = 1;
            req.dwFlags = attempts[i].flags;
            req.iPixelType = PFD_TYPE_RGBA;
            req.cColorBits = attempts[i].color_bits;
            req.cDepthBits = attempts[i].depth_bits;
            req.iLayerType = PFD_MAIN_PLANE;

            int pf = try_wgl ? gl->wglChoosePixelFormat(hdc, &req)
                             : ChoosePixelFormat(hdc, &req);
            if (pf <= 0)
                continue;

            PIXELFORMATDESCRIPTOR desc;
            memset(&desc, 0, sizeof(desc));
            desc.nSize = sizeof(desc);
            int dret = try_wgl
                           ? gl->wglDescribePixelFormat(hdc, pf, sizeof(desc), &desc)
                           : DescribePixelFormat(hdc, pf, sizeof(desc), &desc);
            if (dret <= 0)
                desc = req;

            BOOL set_ok = try_wgl ? gl->wglSetPixelFormat(hdc, pf, &desc)
                                  : SetPixelFormat(hdc, pf, &desc);
            if (!set_ok)
                continue;
            if (try_wgl && gl->wglGetPixelFormat && gl->wglGetPixelFormat(hdc) != pf)
                continue;

            *actual_pfd = desc;
            *used_wgl = try_wgl;
            return pf;
        }
    }
    return 0;
}

typedef struct {
    const GxpRunConfig *cfg;
    GxpBackendResult *res;
    GlProcs *gl;
    uint8_t *rgba_raw;
    uint32_t *canvas;
    uint8_t *tex_rgba;
    HWND hwnd;
    HDC hdc;
    HGLRC hrc;
    GLuint tex;
} GlRunArgs;

static void opengl11_release_resources(GlRunArgs *a, int check_errors) {
    GxpBackendResult *res = a->res;
    int cleanup_ok = 1;

    if (a->hrc && a->gl) {
        if (a->tex && a->gl->glDeleteTextures) {
            a->gl->glDeleteTextures(1, &a->tex);
            a->tex = 0;
        }
        if (a->gl->wglMakeCurrent) {
            if (!a->gl->wglMakeCurrent(NULL, NULL))
                cleanup_ok = 0;
            if (a->gl->wglGetCurrentContext && a->gl->wglGetCurrentContext() != NULL)
                cleanup_ok = 0;
        }
        if (a->gl->wglDeleteContext) {
            if (!a->gl->wglDeleteContext(a->hrc))
                cleanup_ok = 0;
        }
        a->hrc = NULL;
    }
    if (a->hdc && a->hwnd) {
        ReleaseDC(a->hwnd, a->hdc);
        a->hdc = NULL;
    }
    if (a->hwnd) {
        gxp_destroy_window(a->hwnd);
        a->hwnd = NULL;
    }
    gxp_free(a->tex_rgba); a->tex_rgba = NULL;
    gxp_free(a->canvas);   a->canvas = NULL;
    gxp_free(a->rgba_raw); a->rgba_raw = NULL;
    gxp_free(a->gl);       a->gl = NULL;
    gxp_unload_module(&res->mod);

    if (check_errors && !cleanup_ok && res->pixels_passed)
        gxp_set_error(res, "wgl_cleanup_failed", 0, GetLastError());
}

static void opengl11_body(void *arg) {
    GlRunArgs *a = (GlRunArgs *)arg;
    const GxpRunConfig *cfg = a->cfg;
    GxpBackendResult *res = a->res;

    if (!gxp_load_module(cfg, "opengl32.dll", &res->mod)) {
        if (res->mod.app_local_present)
            gxp_set_error(res, "app_local_load_failed", 0, res->mod.load_err);
        else
            gxp_set_unavailable(res, "dll_not_found", 0, res->mod.load_err);
        return;
    }

    a->gl = (GlProcs *)gxp_alloc(sizeof(GlProcs));
    a->rgba_raw = (uint8_t *)gxp_alloc((size_t)GXP_SCENE_W * GXP_SCENE_H * 4u);
    a->canvas = (uint32_t *)gxp_alloc((size_t)GXP_SCENE_W * GXP_SCENE_H * sizeof(uint32_t));
    a->tex_rgba = (uint8_t *)gxp_alloc((size_t)GXP_TEX_W * GXP_TEX_H * 4u);

    if (!a->gl || !a->rgba_raw || !a->canvas || !a->tex_rgba) {
        gxp_set_error(res, "out_of_memory", 0, 0);
        goto cleanup;
    }

    GlProcs *gl = a->gl;
    if (!load_gl_procs(res->mod.handle, gl)) {
        gxp_set_error(res, "missing_gl11_exports", 0, GetLastError());
        goto cleanup;
    }

    a->hwnd = gxp_create_window("GXPDRAW OpenGL 1.1", 1);
    if (!a->hwnd) {
        gxp_set_error(res, "create_window_failed", 0, GetLastError());
        goto cleanup;
    }
    RECT rc;
    memset(&rc, 0, sizeof(rc));
    if (!GetClientRect(a->hwnd, &rc) ||
        (rc.right - rc.left) != GXP_SCENE_W ||
        (rc.bottom - rc.top) != GXP_SCENE_H) {
        gxp_set_error(res, "client_rect_mismatch", 0, GetLastError());
        goto cleanup;
    }

    a->hdc = GetDC(a->hwnd);
    if (!a->hdc) {
        gxp_set_error(res, "get_dc_failed", 0, GetLastError());
        goto cleanup;
    }

    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof(pfd));
    int used_wgl = 0;
    int pf = pick_pixel_format(gl, a->hdc, res->mod.origin == GXP_ORIGIN_APP_LOCAL,
                               &pfd, &used_wgl);
    if (pf <= 0) {
        gxp_set_unavailable(res, "no_pixel_format", 0, GetLastError());
        goto cleanup;
    }
    res->pfd_flags = pfd.dwFlags;

    a->hrc = gl->wglCreateContext(a->hdc);
    if (!a->hrc) {
        gxp_set_unavailable(res, "wgl_create_context_failed", 0, GetLastError());
        goto cleanup;
    }
    if (!gl->wglMakeCurrent(a->hdc, a->hrc)) {
        gxp_set_error(res, "wgl_make_current_failed", 0, GetLastError());
        goto cleanup;
    }
    if ((gl->wglGetCurrentContext && gl->wglGetCurrentContext() != a->hrc) ||
        (gl->wglGetCurrentDC && gl->wglGetCurrentDC() != a->hdc)) {
        gxp_set_error(res, "wgl_current_mismatch", 0, GetLastError());
        goto cleanup;
    }

    const GLubyte *s_vendor = gl->glGetString(GL_VENDOR);
    const GLubyte *s_renderer = gl->glGetString(GL_RENDERER);
    const GLubyte *s_version = gl->glGetString(GL_VERSION);
    gxp_sanitize_copy(res->vendor, (const char *)s_vendor, sizeof(res->vendor));
    gxp_sanitize_copy(res->renderer, (const char *)s_renderer, sizeof(res->renderer));
    gxp_sanitize_copy(res->version, (const char *)s_version, sizeof(res->version));

    if (res->mod.origin == GXP_ORIGIN_APP_LOCAL &&
        (!res->vendor[0] || !res->renderer[0] ||
         gxp_stristr(res->renderer, "unavailable"))) {
        gxp_set_error(res, "invalid_renderer_identity", 0, 0);
        goto cleanup;
    }

    GLint rb = 0, gb = 0, bb = 0, db = 0, gl_dbl = 0;
    gl->glGetIntegerv(GL_RED_BITS, &rb);
    gl->glGetIntegerv(GL_GREEN_BITS, &gb);
    gl->glGetIntegerv(GL_BLUE_BITS, &bb);
    gl->glGetIntegerv(GL_DEPTH_BITS, &db);
    gl->glGetIntegerv(GL_DOUBLEBUFFER, &gl_dbl);

    res->r_bits = (rb > 0) ? (unsigned)rb : (unsigned)pfd.cRedBits;
    res->g_bits = (gb > 0) ? (unsigned)gb : (unsigned)pfd.cGreenBits;
    res->b_bits = (bb > 0) ? (unsigned)bb : (unsigned)pfd.cBlueBits;
    res->depth_bits = (db > 0) ? (unsigned)db : (unsigned)pfd.cDepthBits;
    gxp_strlcpy(res->pixel_format, "RGBA8", sizeof(res->pixel_format));

    if (res->r_bits == 0 || res->g_bits == 0 || res->b_bits == 0) {
        if (cfg->desktop_bpp == 16) {
            res->r_bits = 5; res->g_bits = 6; res->b_bits = 5;
        } else if (cfg->desktop_bpp >= 24) {
            res->r_bits = 8; res->g_bits = 8; res->b_bits = 8;
        }
    }

    if (pfd.iPixelType != PFD_TYPE_RGBA ||
        (res->r_bits > 0 && res->r_bits < 5) ||
        (res->g_bits > 0 && res->g_bits < 5) ||
        (res->b_bits > 0 && res->b_bits < 5)) {
        gxp_set_unavailable(res, "unsupported_bpp", 0, 0);
        goto cleanup;
    }

    if ((pfd.dwFlags & PFD_DOUBLEBUFFER) != 0u && gl_dbl == 0) {
        gxp_set_error(res, "doublebuffer_mismatch", 0, 0);
        goto cleanup;
    }

    /* Drain any pre-existing GL error */
    for (int i = 0; i < 16 && gl->glGetError() != GL_NO_ERROR; ++i)
        ;

    /* Set up 128x128 top-left pixel coordinates; vertex z passed as -z maps [0,1] -> depth [0,1]. */
    gl->glViewport(0, 0, GXP_SCENE_W, GXP_SCENE_H);
    gl->glMatrixMode(GL_PROJECTION);
    gl->glLoadIdentity();
    gl->glOrtho(0.0, (GLdouble)GXP_SCENE_W, (GLdouble)GXP_SCENE_H, 0.0, 0.0, 1.0);
    gl->glMatrixMode(GL_MODELVIEW);
    gl->glLoadIdentity();

    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_LIGHTING);
    gl->glDisable(GL_DITHER);
    gl->glDisable(GL_FOG);
    gl->glDisable(GL_SCISSOR_TEST);
    gl->glDisable(GL_BLEND);
    gl->glDisable(GL_ALPHA_TEST);
    gl->glDisable(GL_TEXTURE_2D);
    gl->glShadeModel(GL_SMOOTH);

    gl->glEnable(GL_DEPTH_TEST);
    gl->glDepthFunc(GL_LESS);
    gl->glDepthMask(GL_TRUE);

    gl->glClearColor((GLclampf)GXP_BG_R / 255.0f,
                     (GLclampf)GXP_BG_G / 255.0f,
                     (GLclampf)GXP_BG_B / 255.0f, 1.0f);
    gl->glClearDepth(1.0);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    /* Pass 1: Solid asymmetric triangle (top-left) */
    gl->glBegin(GL_TRIANGLES);
    gl->glColor4ub(GXP_TRI_R, GXP_TRI_G, GXP_TRI_B, 255);
    gl->glVertex3f(8.0f, 8.0f, -0.50f);
    gl->glVertex3f(56.0f, 8.0f, -0.50f);
    gl->glVertex3f(8.0f, 56.0f, -0.50f);
    gl->glEnd();

    /* Pass 2: Smooth Gouraud RGB triangle (top-right) */
    gl->glBegin(GL_TRIANGLES);
    gl->glColor4ub(GXP_GRAD_A_R, GXP_GRAD_A_G, GXP_GRAD_A_B, 255);
    gl->glVertex3f(94.0f, 8.0f, -0.50f);
    gl->glColor4ub(GXP_GRAD_B_R, GXP_GRAD_B_G, GXP_GRAD_B_B, 255);
    gl->glVertex3f(122.0f, 56.0f, -0.50f);
    gl->glColor4ub(GXP_GRAD_C_R, GXP_GRAD_C_G, GXP_GRAD_C_B, 255);
    gl->glVertex3f(66.0f, 56.0f, -0.50f);
    gl->glEnd();

    /* Pass 3: Depth reject, depth pass, alpha-test cutout, alpha blend (bottom-left) */
    gl_draw_quad(gl, 8.0f, 68.0f, 60.0f, 120.0f, 0.50f,
                 GXP_ZBASE_R, GXP_ZBASE_G, GXP_ZBASE_B, 255);
    gl_draw_quad(gl, 8.0f, 68.0f, 34.0f, 94.0f, 0.80f,
                 GXP_ZFAR_R, GXP_ZFAR_G, GXP_ZFAR_B, 255);
    gl_draw_quad(gl, 34.0f, 68.0f, 60.0f, 94.0f, 0.25f,
                 GXP_ZNEAR_R, GXP_ZNEAR_G, GXP_ZNEAR_B, 255);

    gl->glEnable(GL_ALPHA_TEST);
    gl->glAlphaFunc(GL_GREATER, 128.0f / 255.0f);
    gl_draw_quad(gl, 8.0f, 94.0f, 34.0f, 120.0f, 0.10f,
                 GXP_AREJ_R, GXP_AREJ_G, GXP_AREJ_B, GXP_AREJ_A);
    gl_draw_quad(gl, 8.0f, 94.0f, 34.0f, 120.0f, 0.30f,
                 GXP_APASS_R, GXP_APASS_G, GXP_APASS_B, 255);
    gl->glDisable(GL_ALPHA_TEST);

    gl->glEnable(GL_BLEND);
    gl->glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl_draw_quad(gl, 34.0f, 94.0f, 60.0f, 120.0f, 0.25f,
                 GXP_BLEND_R, GXP_BLEND_G, GXP_BLEND_B, GXP_BLEND_A);
    gl->glDisable(GL_BLEND);

    /* Pass 4: 16x16 4-quadrant 2D texture mapping (bottom-right) */
    gxp_fill_texture_rgba(a->tex_rgba);
    gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl->glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl->glGenTextures(1, &a->tex);
    gl->glBindTexture(GL_TEXTURE_2D, a->tex);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    gl->glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GXP_TEX_W, GXP_TEX_H, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, a->tex_rgba);
    gl->glEnable(GL_TEXTURE_2D);

    gl->glBegin(GL_TRIANGLES);
    gl->glColor4ub(255, 255, 255, 255);
    gl->glTexCoord2f(0.0f, 0.0f); gl->glVertex3f(68.0f,  68.0f, -0.40f);
    gl->glTexCoord2f(1.0f, 0.0f); gl->glVertex3f(120.0f, 68.0f, -0.40f);
    gl->glTexCoord2f(1.0f, 1.0f); gl->glVertex3f(120.0f, 120.0f, -0.40f);
    gl->glTexCoord2f(0.0f, 0.0f); gl->glVertex3f(68.0f,  68.0f, -0.40f);
    gl->glTexCoord2f(1.0f, 1.0f); gl->glVertex3f(120.0f, 120.0f, -0.40f);
    gl->glTexCoord2f(0.0f, 1.0f); gl->glVertex3f(68.0f,  120.0f, -0.40f);
    gl->glEnd();
    gl->glDisable(GL_TEXTURE_2D);

    gl->glFinish();

    if (pfd.dwFlags & PFD_DOUBLEBUFFER) {
        gl->glReadBuffer(GL_BACK);
        gxp_strlcpy(res->readback_path, "glReadPixels_GL_BACK", sizeof(res->readback_path));
    } else {
        gl->glReadBuffer(GL_FRONT);
        gxp_strlcpy(res->readback_path, "glReadPixels_GL_FRONT", sizeof(res->readback_path));
    }
    gl->glReadPixels(0, 0, GXP_SCENE_W, GXP_SCENE_H, GL_RGBA, GL_UNSIGNED_BYTE, a->rgba_raw);

    GLenum err = gl->glGetError();
    res->gl_err = (DWORD)err;
    if (err != GL_NO_ERROR) {
        gxp_set_error(res, "gl_error", 0, 0);
        goto cleanup;
    }

    if (pfd.dwFlags & PFD_DOUBLEBUFFER) {
        BOOL swap_ok = (used_wgl && gl->wglSwapBuffers)
                           ? gl->wglSwapBuffers(a->hdc)
                           : SwapBuffers(a->hdc);
        if (!swap_ok) {
            gxp_set_error(res, "swap_buffers_failed", 0, GetLastError());
            goto cleanup;
        }
        err = gl->glGetError();
        if (err != GL_NO_ERROR) {
            res->gl_err = (DWORD)err;
            gxp_set_error(res, "gl_swap_error", 0, 0);
            goto cleanup;
        }
    }

    /* Convert OpenGL bottom-up RGBA into canonical top-down 0x00RRGGBB */
    for (unsigned y = 0; y < GXP_SCENE_H; ++y) {
        const uint8_t *src = a->rgba_raw + (size_t)(GXP_SCENE_H - 1u - y) * GXP_SCENE_W * 4u;
        uint32_t *dst = a->canvas + y * GXP_SCENE_W;
        for (unsigned x = 0; x < GXP_SCENE_W; ++x) {
            dst[x] = ((uint32_t)src[x * 4 + 0] << 16) |
                     ((uint32_t)src[x * 4 + 1] << 8) |
                     (uint32_t)src[x * 4 + 2];
        }
    }

    int is_generic = ((pfd.dwFlags & PFD_GENERIC_FORMAT) != 0) &&
                     ((pfd.dwFlags & PFD_GENERIC_ACCELERATED) == 0);
    int is_sw_name = gxp_looks_software_name(res->vendor, res->renderer) ||
                     gxp_stristr(res->renderer, "comparator");
    int is_software;
    if (res->mod.origin == GXP_ORIGIN_APP_LOCAL) {
        is_software = is_sw_name ||
                      (is_generic && (!res->renderer[0] || gxp_stristr(res->vendor, "microsoft")));
    } else {
        is_software = is_generic || is_sw_name;
    }

    gxp_evaluate_3d(cfg, res, a->canvas, is_software);

cleanup:
    opengl11_release_resources(a, 1);
}

void gxp_run_opengl11(const GxpRunConfig *cfg, GxpBackendResult *res) {
    gxp_result_init(res, "opengl11", "opengl32.dll");
    GlRunArgs args;
    memset(&args, 0, sizeof(args));
    args.cfg = cfg;
    args.res = res;

    DWORD exc_code = 0, exc_addr = 0;
    if (gxp_seh_call(opengl11_body, &args, &exc_code, &exc_addr)) {
        res->exc_code = exc_code;
        res->exc_addr = exc_addr;
        gxp_set_error(res, "seh_exception", 0, 0);
        /* Avoid invoking potentially faulted DLL pointers on SEH recovery;
         * FreeLibrary triggers DLL_PROCESS_DETACH cleanup inside the DLL. */
        args.hrc = NULL;
        args.tex = 0;
        opengl11_release_resources(&args, 0);
    }
}
