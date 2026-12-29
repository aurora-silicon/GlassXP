/* GlassXP NT5 standard OpenGL 1.1 app-local smoke check (GXPGLCHK.EXE).
 *
 * Linked strictly against standard -lopengl32 -lgdi32 -luser32 -lkernel32
 * with zero private headers, zero private imports, zero CRT, and zero Ring-3
 * port I/O instructions.
 *
 * Stage beside app-local OPENGL32.DLL + GXPGPU.DLL on Windows 2000 Pro SP4
 * or XP Pro SP3 and run from a command prompt:
 *   GXPGLCHK.EXE [/hw]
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
#include <windows.h>
#include "../../include/gxp_os.h"
#include <GL/gl.h>

#define CHK_W 320
#define CHK_H 240
#define DIB_W 64
#define DIB_H 64

static volatile DWORD g_data_anchor = 0x474C4331u;

static void zero_bytes(void *ptr, unsigned n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    unsigned i;
    for (i = 0u; i < n; ++i)
        p[i] = 0u;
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

static int abs_diff(unsigned a, unsigned b) {
    return (a >= b) ? (int)(a - b) : (int)(b - a);
}

static GLenum drain_gl_errors(void) {
    GLenum first = GL_NO_ERROR;
    int i;
    for (i = 0; i < 16; ++i) {
        GLenum err = glGetError();
        if (err == GL_NO_ERROR)
            break;
        if (first == GL_NO_ERROR)
            first = err;
    }
    return first;
}

static int check_no_gl_err(const char *stage) {
    GLenum err = drain_gl_errors();
    if (err != GL_NO_ERROR) {
        char line[128];
        wsprintfA(line, "GL_ERR=%s gl_err=0x%04X\r\n", stage, (unsigned)err);
        out_str(line);
        return 0;
    }
    return 1;
}

static int check_px(GLint x, GLint y, unsigned r, unsigned g, unsigned b, int tol) {
    unsigned char px[4] = { 0u, 0u, 0u, 0u };
    GLenum err;
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    err = drain_gl_errors();
    if (err != GL_NO_ERROR) {
        char line[96];
        wsprintfA(line, "PIXEL_ERR=(%ld,%ld) gl_err=0x%04X\r\n",
                  (long)x, (long)y, (unsigned)err);
        out_str(line);
        return 0;
    }
    if (abs_diff(px[0], r) <= tol &&
        abs_diff(px[1], g) <= tol &&
        abs_diff(px[2], b) <= tol) {
        return 1;
    }
    {
        char line[128];
        wsprintfA(line, "PIXEL_MISMATCH=(%ld,%ld) got=(%u,%u,%u) exp=(%u,%u,%u)\r\n",
                  (long)x, (long)y,
                  (unsigned)px[0], (unsigned)px[1], (unsigned)px[2],
                  r, g, b);
        out_str(line);
    }
    return 0;
}

static int check_dib_px(const DWORD *dib_px, unsigned x, unsigned y_gl,
                        unsigned r, unsigned g, unsigned b, int tol) {
    DWORD px = dib_px[y_gl * DIB_W + x];
    unsigned gr = (unsigned)((px >> 16) & 0xFFu);
    unsigned gg = (unsigned)((px >> 8) & 0xFFu);
    unsigned gb = (unsigned)(px & 0xFFu);
    if (abs_diff(gr, r) <= tol &&
        abs_diff(gg, g) <= tol &&
        abs_diff(gb, b) <= tol) {
        return 1;
    }
    {
        char line[128];
        wsprintfA(line, "DIB_MISMATCH=(%u,%u) got=(%u,%u,%u) exp=(%u,%u,%u)\r\n",
                  x, y_gl, gr, gg, gb, r, g, b);
        out_str(line);
    }
    return 0;
}

static void quad_z(GLfloat x0, GLfloat y0, GLfloat x1, GLfloat y1, GLfloat z,
                   GLubyte r, GLubyte g, GLubyte b, GLubyte a) {
    glColor4ub(r, g, b, a);
    glBegin(GL_TRIANGLES);
    glVertex3f(x0, y0, z); glVertex3f(x1, y0, z); glVertex3f(x1, y1, z);
    glVertex3f(x0, y0, z); glVertex3f(x1, y1, z); glVertex3f(x0, y1, z);
    glEnd();
}

static void tex_quad_z(GLfloat x0, GLfloat y0, GLfloat x1, GLfloat y1, GLfloat z,
                       GLubyte r, GLubyte g, GLubyte b, GLubyte a) {
    glColor4ub(r, g, b, a);
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0.0f, 0.0f); glVertex3f(x0, y0, z);
    glTexCoord2f(1.0f, 0.0f); glVertex3f(x1, y0, z);
    glTexCoord2f(1.0f, 1.0f); glVertex3f(x1, y1, z);
    glTexCoord2f(0.0f, 0.0f); glVertex3f(x0, y0, z);
    glTexCoord2f(1.0f, 1.0f); glVertex3f(x1, y1, z);
    glTexCoord2f(0.0f, 1.0f); glVertex3f(x0, y1, z);
    glEnd();
}

/* Verify clean session release + second-context acquisition + actual GDI
 * present pixel delivery into a 32-bit bottom-up DIBSection (independent of
 * 4-bit VGA desktop color depth). */
static int verify_dib_reacquire_and_present(void) {
    BITMAPINFO bmi;
    HDC mem_dc = NULL;
    HBITMAP dib = NULL;
    HGDIOBJ old_bmp = NULL;
    HGLRC hrc2 = NULL;
    void *bits = NULL;
    PIXELFORMATDESCRIPTOR req_pfd, got_pfd;
    int pf2 = 0;
    int ok = 0;

    zero_bytes(&bmi, (unsigned)sizeof(bmi));
    bmi.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = DIB_W;
    bmi.bmiHeader.biHeight = DIB_H; /* bottom-up: row y_gl == OpenGL y_gl */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    mem_dc = CreateCompatibleDC(NULL);
    if (!mem_dc) {
        out_str("RESULT=FAIL\r\nSTAGE=DibCreateCompatibleDC\r\n");
        return 0;
    }
    dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0u);
    if (!dib || !bits) {
        out_str("RESULT=FAIL\r\nSTAGE=DibCreateDIBSection\r\n");
        goto dib_cleanup;
    }
    old_bmp = SelectObject(mem_dc, dib);
    if (!old_bmp) {
        out_str("RESULT=FAIL\r\nSTAGE=DibSelectObject\r\n");
        goto dib_cleanup;
    }
    if (GetPixelFormat(mem_dc) != 0) {
        out_str("RESULT=FAIL\r\nSTAGE=DibInitialGetPixelFormat\r\n");
        goto dib_cleanup;
    }

    zero_bytes(&req_pfd, (unsigned)sizeof(req_pfd));
    req_pfd.nSize = (WORD)sizeof(req_pfd);
    req_pfd.nVersion = 1;
    req_pfd.dwFlags = PFD_DRAW_TO_BITMAP | PFD_SUPPORT_OPENGL;
    req_pfd.iPixelType = PFD_TYPE_RGBA;
    req_pfd.cColorBits = 32;
    req_pfd.cDepthBits = 16;
    req_pfd.iLayerType = PFD_MAIN_PLANE;

    pf2 = ChoosePixelFormat(mem_dc, &req_pfd);
    zero_bytes(&got_pfd, (unsigned)sizeof(got_pfd));
    got_pfd.nSize = (WORD)sizeof(got_pfd);
    got_pfd.nVersion = 1;
    if (pf2 <= 0 ||
        DescribePixelFormat(mem_dc, pf2, (UINT)sizeof(got_pfd), &got_pfd) <= 0 ||
        !SetPixelFormat(mem_dc, pf2, &got_pfd) ||
        GetPixelFormat(mem_dc) != pf2) {
        out_str("RESULT=FAIL\r\nSTAGE=DibPixelFormat\r\n");
        goto dib_cleanup;
    }

    hrc2 = wglCreateContext(mem_dc);
    if (!hrc2 || !wglMakeCurrent(mem_dc, hrc2) ||
        wglGetCurrentContext() != hrc2 || wglGetCurrentDC() != mem_dc) {
        out_str("RESULT=FAIL\r\nSTAGE=DibReacquireContext\r\n");
        goto dib_cleanup;
    }

    glViewport(0, 0, DIB_W, DIB_H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, (GLdouble)DIB_W, 0.0, (GLdouble)DIB_H, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    glClearColor(17.0f / 255.0f, 136.0f / 255.0f, 221.0f / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    /* Asymmetric quadrants catch any Y-flip or R/B swap during GDI present. */
    quad_z(8.0f, 8.0f, 28.0f, 28.0f, 0.0f, 221u, 51u, 34u, 255u);
    quad_z(36.0f, 36.0f, 56.0f, 56.0f, 0.0f, 34u, 204u, 68u, 255u);
    glFinish();

    if (!check_no_gl_err("dib_draw")) {
        out_str("RESULT=FAIL\r\nSTAGE=DibDrawError\r\n");
        goto dib_cleanup;
    }

    glReadBuffer((got_pfd.dwFlags & PFD_DOUBLEBUFFER) ? GL_BACK : GL_FRONT);
    if (!check_px(4, 4, 17u, 136u, 221u, 1) ||
        !check_px(18, 18, 221u, 51u, 34u, 1) ||
        !check_px(46, 46, 34u, 204u, 68u, 1)) {
        out_str("RESULT=FAIL\r\nSTAGE=DibReadPixels\r\n");
        goto dib_cleanup;
    }

    if ((got_pfd.dwFlags & PFD_DOUBLEBUFFER) != 0u) {
        if (!SwapBuffers(mem_dc) || !check_no_gl_err("dib_swap")) {
            out_str("RESULT=FAIL\r\nSTAGE=DibSwapBuffers\r\n");
            goto dib_cleanup;
        }
    }
    GdiFlush();

    {
        const DWORD *dib_px = (const DWORD *)bits;
        if (!check_dib_px(dib_px, 4u, 4u, 17u, 136u, 221u, 1) ||
            !check_dib_px(dib_px, 18u, 18u, 221u, 51u, 34u, 1) ||
            !check_dib_px(dib_px, 46u, 46u, 34u, 204u, 68u, 1)) {
            out_str("RESULT=FAIL\r\nSTAGE=DibPresentPixels\r\n");
            goto dib_cleanup;
        }
    }

    if (!wglMakeCurrent(NULL, NULL) || wglGetCurrentContext() != NULL ||
        wglGetCurrentDC() != NULL || !wglDeleteContext(hrc2)) {
        out_str("RESULT=FAIL\r\nSTAGE=DibContextCleanup\r\n");
        hrc2 = NULL;
        goto dib_cleanup;
    }
    hrc2 = NULL;
    ok = 1;

dib_cleanup:
    if (hrc2) {
        (void)wglMakeCurrent(NULL, NULL);
        (void)wglDeleteContext(hrc2);
    }
    if (old_bmp && mem_dc)
        SelectObject(mem_dc, old_bmp);
    if (dib)
        DeleteObject(dib);
    if (mem_dc)
        DeleteDC(mem_dc);
    return ok;
}

void entry(void) {
    OSVERSIONINFOA ovi;
    WNDCLASSA wc;
    RECT rc;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                  WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    HINSTANCE hinst;
    HWND hwnd = NULL;
    HDC hdc = NULL;
    HGLRC hrc = NULL;
    PIXELFORMATDESCRIPTOR pfd, got_pfd;
    int pf = 0, dbl = 0, class_reg = 0;
    int ogl_local = 0, gpu_local = 0;
    int req_hw = parse_require_hw();
    char line[256];
    const char *vendor, *renderer, *version;
    DWORD exit_code = 0u;
    GLuint tex = 0u, tex_blend = 0u;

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
    ogl_local = is_module_app_local("OPENGL32.DLL");
    gpu_local = is_module_app_local("GXPGPU.DLL");
    wsprintfA(line, "OS=NT %lu.%lu.%lu (%s)\r\nOGL_APP_LOCAL=%d\r\nGPU_APP_LOCAL=%d\r\n",
              (unsigned long)os.major,
              (unsigned long)os.minor,
              (unsigned long)os.build,
              ovi.szCSDVersion[0] ? ovi.szCSDVersion : "RTM",
              ogl_local, gpu_local);
    out_str(line);

    if (req_hw && (!ogl_local || !gpu_local)) {
        out_str("RESULT=FAIL\r\nSTAGE=RequireAppLocal\r\n");
        ExitProcess(1u);
    }

    hinst = GetModuleHandleA(NULL);
    zero_bytes(&wc, (unsigned)sizeof(wc));
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = "GlassXPGLChkWnd";
    if (!RegisterClassA(&wc)) {
        out_str("RESULT=FAIL\r\nSTAGE=RegisterClassA\r\n");
        ExitProcess(1u);
    }
    class_reg = 1;

    rc.left = 0; rc.top = 0; rc.right = CHK_W; rc.bottom = CHK_H;
    AdjustWindowRect(&rc, style, FALSE);
    hwnd = CreateWindowExA(WS_EX_TOPMOST, wc.lpszClassName, "GlassXP GL Check",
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
        (rc.right - rc.left) != CHK_W || (rc.bottom - rc.top) != CHK_H) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=ClientRect (%ldx%ld)\r\n",
                  (long)(rc.right - rc.left), (long)(rc.bottom - rc.top));
        out_str(line);
        exit_code = 2u;
        goto cleanup;
    }

    hdc = GetDC(hwnd);
    if (!hdc) {
        out_str("RESULT=FAIL\r\nSTAGE=GetDC\r\n");
        exit_code = 3u;
        goto cleanup;
    }

    if (GetPixelFormat(hdc) != 0) {
        out_str("RESULT=FAIL\r\nSTAGE=InitialGetPixelFormat\r\n");
        exit_code = 4u;
        goto cleanup;
    }

    zero_bytes(&pfd, (unsigned)sizeof(pfd));
    pfd.nSize = (WORD)sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 24;
    pfd.cDepthBits = 16;
    pfd.iLayerType = PFD_MAIN_PLANE;

    pf = ChoosePixelFormat(hdc, &pfd);
    if (pf <= 0 || !SetPixelFormat(hdc, pf, &pfd) || GetPixelFormat(hdc) != pf) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=PixelFormat (pf=%d err=0x%08lX)\r\n",
                  pf, (unsigned long)GetLastError());
        out_str(line);
        exit_code = 5u;
        goto cleanup;
    }
    zero_bytes(&got_pfd, (unsigned)sizeof(got_pfd));
    got_pfd.nSize = (WORD)sizeof(got_pfd);
    got_pfd.nVersion = 1;
    if (DescribePixelFormat(hdc, pf, (UINT)sizeof(got_pfd), &got_pfd) <= 0 ||
        (got_pfd.dwFlags & (PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER)) !=
            (PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER) ||
        got_pfd.iPixelType != PFD_TYPE_RGBA ||
        got_pfd.cDepthBits < 16 ||
        (req_hw && (got_pfd.dwFlags & PFD_GENERIC_FORMAT) != 0u)) {
        out_str("RESULT=FAIL\r\nSTAGE=DescribePixelFormat\r\n");
        exit_code = 6u;
        goto cleanup;
    }

    hrc = wglCreateContext(hdc);
    if (!hrc || !wglMakeCurrent(hdc, hrc) ||
        wglGetCurrentContext() != hrc || wglGetCurrentDC() != hdc) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=wglCreateContext (err=0x%08lX)\r\n",
                  (unsigned long)GetLastError());
        out_str(line);
        exit_code = 7u;
        goto cleanup;
    }

    vendor = (const char *)glGetString(GL_VENDOR);
    renderer = (const char *)glGetString(GL_RENDERER);
    version = (const char *)glGetString(GL_VERSION);
    glGetIntegerv(GL_DOUBLEBUFFER, &dbl);

    wsprintfA(line, "VENDOR=%s\r\nRENDERER=%s\r\nVERSION=%s\r\nDOUBLEBUFFER=%d\r\n",
              vendor ? vendor : "NULL",
              renderer ? renderer : "NULL",
              version ? version : "NULL",
              dbl);
    out_str(line);

    if (req_hw && (!str_eq(renderer, "Apple M3 Max") || !str_eq(vendor, "GlassXP"))) {
        out_str("RESULT=FAIL\r\nSTAGE=RequireHardwareRenderer\r\n");
        exit_code = 8u;
        goto cleanup;
    }
    if (dbl != 1) {
        out_str("RESULT=FAIL\r\nSTAGE=GdiDoubleBufferInterop\r\n");
        exit_code = 9u;
        goto cleanup;
    }

    glViewport(0, 0, CHK_W, CHK_H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, (GLdouble)CHK_W, 0.0, (GLdouble)CHK_H, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    if (!check_no_gl_err("init")) {
        out_str("RESULT=FAIL\r\nSTAGE=InitGLError\r\n");
        exit_code = 9u;
        goto cleanup;
    }

    /* 1. 2x2 RGBA texture GL_REPLACE (dark vertex color catches GL_MODULATE bug) */
    {
        static const unsigned char tex_px[16] = {
            240u,  20u,  30u, 255u,
             20u, 220u,  40u, 255u,
             30u,  50u, 230u, 255u,
            230u, 210u,  20u, 255u
        };
        glClearColor(16.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex_px);
        glEnable(GL_TEXTURE_2D);
        tex_quad_z(16.0f, 16.0f, 144.0f, 144.0f, 0.0f, 32u, 64u, 96u, 255u);
        glFinish();
        glDisable(GL_TEXTURE_2D);
        if (!check_no_gl_err("tex") ||
            !check_px(4, 4, 16u, 32u, 48u, 1) ||
            !check_px(48, 48, 240u, 20u, 30u, 1) ||
            !check_px(112, 48, 20u, 220u, 40u, 1) ||
            !check_px(48, 112, 30u, 50u, 230u, 1) ||
            !check_px(112, 112, 230u, 210u, 20u, 1)) {
            out_str("RESULT=FAIL\r\nSTAGE=TextureReadback\r\n");
            exit_code = 10u;
            goto cleanup;
        }
        out_str("TEX_TEST=PASS\r\n");
    }

    /* 2. 16-bit GL_LESS depth test + alpha-test cutout preserving Z */
    glClearColor(16.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 1.0f);
    glClearDepth(1.0);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glEnable(GL_DEPTH_TEST);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    quad_z(40.0f, 40.0f, 200.0f, 200.0f, 0.0f, 30u, 200u, 60u, 255u);
    quad_z(120.0f, 40.0f, 280.0f, 200.0f, -0.6f, 240u, 20u, 20u, 255u);
    quad_z(60.0f, 60.0f, 140.0f, 140.0f, 0.6f, 20u, 60u, 240u, 255u);
    quad_z(100.0f, 100.0f, 180.0f, 180.0f, 0.1f, 240u, 240u, 20u, 255u);
    quad_z(70.0f, 70.0f, 100.0f, 100.0f, 0.6f, 220u, 20u, 220u, 255u);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 128.0f / 255.0f);
    quad_z(210.0f, 60.0f, 270.0f, 110.0f, 0.8f, 250u, 250u, 250u, 64u);
    quad_z(210.0f, 60.0f, 270.0f, 110.0f, 0.2f, 232u, 168u, 24u, 255u);
    glDisable(GL_ALPHA_TEST);
    glFinish();
    glDisable(GL_DEPTH_TEST);
    if (!check_no_gl_err("depth") ||
        !check_px(10, 10, 16u, 32u, 48u, 1) ||
        !check_px(160, 60, 30u, 200u, 60u, 1) ||
        !check_px(240, 140, 240u, 20u, 20u, 1) ||
        !check_px(120, 120, 20u, 60u, 240u, 1) ||
        !check_px(160, 160, 240u, 240u, 20u, 1) ||
        !check_px(85, 85, 20u, 60u, 240u, 1) ||
        !check_px(240, 85, 232u, 168u, 24u, 1)) {
        out_str("RESULT=FAIL\r\nSTAGE=DepthReadback\r\n");
        exit_code = 11u;
        goto cleanup;
    }
    out_str("DEPTH_TEST=PASS\r\n");

    /* 3. Alpha blend (untextured + 2x2 RGBA GL_REPLACE textured) + SwapBuffers */
    {
        static const unsigned char tex_alpha[16] = {
            200u,  40u,  80u, 128u,
            240u, 240u,  10u,   0u,
            220u, 180u,  30u, 255u,
            200u, 200u,  40u,  64u
        };
        glClearColor(40.0f / 255.0f, 80.0f / 255.0f, 200.0f / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        quad_z(20.0f, 40.0f, 100.0f, 180.0f, 0.0f, 200u, 120u, 40u, 128u);
        quad_z(120.0f, 40.0f, 200.0f, 180.0f, 0.0f, 250u, 10u, 10u, 0u);
        glGenTextures(1, &tex_blend);
        glBindTexture(GL_TEXTURE_2D, tex_blend);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex_alpha);
        glEnable(GL_TEXTURE_2D);
        tex_quad_z(220.0f, 60.0f, 300.0f, 140.0f, 0.0f, 10u, 10u, 10u, 10u);
        glFinish();
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_BLEND);
        if (!check_no_gl_err("blend") ||
            !check_px(60, 110, 120u, 100u, 120u, 2) ||
            !check_px(160, 110, 40u, 80u, 200u, 1) ||
            !check_px(240, 80, 120u, 60u, 140u, 2) ||
            !check_px(280, 80, 40u, 80u, 200u, 1) ||
            !check_px(240, 120, 220u, 180u, 30u, 1) ||
            !check_px(280, 120, 80u, 110u, 160u, 2)) {
            out_str("RESULT=FAIL\r\nSTAGE=BlendReadback\r\n");
            exit_code = 12u;
            goto cleanup;
        }
        out_str("BLEND_TEST=PASS\r\n");
    }

    if (!SwapBuffers(hdc) || !check_no_gl_err("swap")) {
        wsprintfA(line, "RESULT=FAIL\r\nSTAGE=SwapBuffers (err=0x%08lX)\r\n",
                  (unsigned long)GetLastError());
        out_str(line);
        exit_code = 13u;
        goto cleanup;
    }
    out_str("SWAP_TEST=PASS\r\n");

    /* 4. Explicit texture/context teardown + session release verification */
    if (tex != 0u) {
        glDeleteTextures(1, &tex);
        tex = 0u;
    }
    if (tex_blend != 0u) {
        glDeleteTextures(1, &tex_blend);
        tex_blend = 0u;
    }
    if (!check_no_gl_err("delete_textures") ||
        !wglMakeCurrent(NULL, NULL) ||
        wglGetCurrentContext() != NULL ||
        wglGetCurrentDC() != NULL ||
        !wglDeleteContext(hrc)) {
        out_str("RESULT=FAIL\r\nSTAGE=ContextCleanup\r\n");
        hrc = NULL;
        exit_code = 14u;
        goto cleanup;
    }
    hrc = NULL;
    if (GetPixelFormat(hdc) != pf) {
        out_str("RESULT=FAIL\r\nSTAGE=PostDeleteGetPixelFormat\r\n");
        exit_code = 14u;
        goto cleanup;
    }
    out_str("CLEANUP_TEST=PASS\r\n");

    /* 5. Second-session re-acquisition + direct 32-bit DIB present readback */
    if (!verify_dib_reacquire_and_present()) {
        exit_code = 15u;
        goto cleanup;
    }
    out_str("DIB_PRESENT_TEST=PASS\r\nRESULT=PASS\r\n");

cleanup:
    if (hrc) {
        if (tex != 0u)
            glDeleteTextures(1, &tex);
        if (tex_blend != 0u)
            glDeleteTextures(1, &tex_blend);
        (void)wglMakeCurrent(NULL, NULL);
        (void)wglDeleteContext(hrc);
    }
    if (hdc && hwnd)
        ReleaseDC(hwnd, hdc);
    if (hwnd) {
        DestroyWindow(hwnd);
        pump_messages(NULL);
    }
    if (class_reg)
        UnregisterClassA("GlassXPGLChkWnd", hinst);
    ExitProcess(exit_code);
}
