// SPDX-License-Identifier: MIT
/*
 * Freestanding NT 5 x86 OpenGL 1.1 3D benchmark (GXPFPS.EXE) for
 * disposable offline Windows 2000, XP SP3 and XP x64 SP2 (WOW64) lab guests
 * running the GlassXP bridge driver and app-local C:\GXP\RENDER stack.
 *
 * - Pure i386 freestanding PE32 (subsystem 5.0), zero CRT, zero libgcc,
 *   zero Ring-3 port I/O, zero network/media/input injection, zero raw
 *   strings in stdout.
 * - Dynamically loads ONLY C:\GXP\RENDER\GXPGPU.DLL and
 *   C:\GXP\RENDER\OPENGL32.DLL (no system fallback, no GDI32 pixel-format
 *   or SwapBuffers wrappers), requires live "Apple M3 Max" renderer and
 *   "GlassXP" vendor, genuine visible 320x240 WGL window, repeatable
 *   textured rotating 3D geometry with depth testing, warmup, and exactly
 *   30 timed frames measured via QueryPerformanceCounter.
 * - Verifies distinct expected pixel samples via out-of-timing glReadPixels
 *   and proves actual visible GDI transfer on every frame via GXP_LAB_SWAP=1
 *   and unique named semaphore "GlassXP.GameSwap.1" (never creating
 *   "GlassXP.GameAck.1", rejecting pre-existing collisions).
 * - In dedicated /trace mode, strictly after full pass and post-teardown
 *   bridge idle verification, writes base-100 decomposed ELAPSED_MS to
 *   C:\GXP\fpshi.STA, C:\GXP\fpsmid.STA, and C:\GXP\fpslo.STA using
 *   desktop.c's exact GXPN5V1 format with CREATE_NEW | FILE_FLAG_WRITE_THROUGH.
 */
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#include <windows.h>
#include <tlhelp32.h>
#include <GL/gl.h>
#include "../../include/gxp.h"
#include "../../include/gxp_os.h"
#include "../../drivers/graphics/gxp_gpu_abi.h"

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFFu)
#endif
#ifndef ERROR_ALREADY_EXISTS
#define ERROR_ALREADY_EXISTS 183u
#endif
#ifndef ERROR_FILE_NOT_FOUND
#define ERROR_FILE_NOT_FOUND 2u
#endif
#ifndef ERROR_ACCESS_DENIED
#define ERROR_ACCESS_DENIED 5u
#endif
#ifndef LOAD_WITH_ALTERED_SEARCH_PATH
#define LOAD_WITH_ALTERED_SEARCH_PATH 0x00000008u
#endif

#define BENCH_W                 320
#define BENCH_H                 240
#define BENCH_TEX_SIZE          16
#define BENCH_WARMUP_EXTRA      2u   /* Pose A (1) + 2 rotating warmup = 3 */
#define BENCH_WARMUP_TOTAL      (1u + BENCH_WARMUP_EXTRA)
#define BENCH_FRAMES            30u
#define BENCH_TIMED_TIMEOUT_MS  180000u
#define BENCH_TOTAL_TIMEOUT_MS  240000u
#define BENCH_MAX_ELAPSED_MS    999999u
#define BENCH_PIXEL_TOL         2u
#define BENCH_MIN_POSE_DELTA    80u
#define BENCH_PROBE_COUNT       8u

#define LOCAL_GPU_PATH          "C:\\GXP\\RENDER\\GXPGPU.DLL"
#define LOCAL_GL_PATH           "C:\\GXP\\RENDER\\OPENGL32.DLL"
#define TRACE_DIR_PATH          "C:\\GXP"
#define TRACE_START_PATH        "C:\\GXP\\fpsbegin.STA"
#define TRACE_END_PATH          "C:\\GXP\\fpsend.STA"
#define TRACE_HI_PATH           "C:\\GXP\\fpshi.STA"
#define TRACE_MID_PATH          "C:\\GXP\\fpsmid.STA"
#define TRACE_LO_PATH           "C:\\GXP\\fpslo.STA"
#define TRACE_MS_PATH(name)     "C:\\GXP\\" name ".STA"
#define TRACE_MS_FREE(prefix)   (path_is_absent(TRACE_MS_PATH(prefix "hi")) && \
                                 path_is_absent(TRACE_MS_PATH(prefix "mid")) && \
                                 path_is_absent(TRACE_MS_PATH(prefix "lo")))
#define TRACE_MS_WRITE(prefix, ms) \
    (write_trace_code(TRACE_MS_PATH(prefix "hi"), prefix "hi", (ms) / 10000u) && \
     write_trace_code(TRACE_MS_PATH(prefix "mid"), prefix "mid", (ms) / 100u % 100u) && \
     write_trace_code(TRACE_MS_PATH(prefix "lo"), prefix "lo", (ms) % 100u))
#define BENCH_SWAP_SEM          "GlassXP.GameSwap.1"
#define BENCH_SWAP_ACK          "GlassXP.GameAck.1"
#define BENCH_SWAP_ENV          "GXP_LAB_SWAP"
#define BENCH_WND_CLASS         "GlassXPBenchWnd"

/* Deterministic exit codes: 0 on full pass, 10..64 on failure. */
enum {
    RC_OK                 = 0,

    /* 10..17: OS, arguments, trace collisions, and bridge pre-flight */
    RC_BAD_OS             = 10,
    RC_BAD_ARGS           = 11,
    RC_NO_TRACE_DIR       = 12,
    RC_TRACE_EXISTS       = 13,
    RC_NO_BRIDGE          = 14,
    RC_NO_GPU_CAP         = 15,
    RC_GPU_NOT_READY      = 16,
    RC_GPU_BUSY           = 17,

    /* 18..29: Swap sync, env, and strict app-local DLL load */
    RC_SEM_CREATE         = 18,
    RC_SEM_EXISTS         = 19,
    RC_ACK_EXISTS         = 20,
    RC_ENV_SET            = 21,
    RC_NO_LOCAL_GPU       = 22,
    RC_NO_LOCAL_GL        = 23,
    RC_DLL_PRELOADED      = 24,
    RC_LOAD_GPU           = 25,
    RC_LOAD_GL            = 26,
    RC_WRONG_GPU_PATH     = 27,
    RC_WRONG_GL_PATH      = 28,
    RC_MISSING_EXPORTS    = 29,

    /* 30..35: Visible 320x240 WGL window & Apple M3 Max identity */
    RC_WINDOW             = 30,
    RC_WINDOW_HIDDEN      = 31,
    RC_PIXEL_FORMAT       = 32,
    RC_WGL_CONTEXT        = 33,
    RC_BAD_RENDERER       = 34,
    RC_BAD_VENDOR         = 35,

    /* 40..51: Warmup, timed 30-frame QPC benchmark, swaps & GL readbacks */
    RC_GL_ERROR           = 40,
    RC_READBACK_A         = 41,
    RC_NO_SWAP_PROOF      = 42,
    RC_EXTRA_SWAP         = 43,
    RC_TIMEOUT            = 44,
    RC_QPC_FAIL           = 45,
    RC_WINDOW_CLOSED      = 46,
    RC_SWAP_FAIL          = 47,
    RC_QPC_BAD_DELTA      = 48,
    RC_ELAPSED_OVERFLOW   = 49,
    RC_READBACK_B         = 50,
    RC_READBACK_STATIC    = 51,

    /* 60..64: Teardown, post-exit bridge idle check, and /trace output */
    RC_CLEANUP_GL         = 60,
    RC_CLEANUP_DLL        = 61,
    RC_GPU_LEAKED         = 62,
    RC_TRACE_WRITE        = 64
};

/* Dynamically resolved local WGL, GL 1.1, and GXPGPU entrypoints. */
typedef const char *(__cdecl *PFN_g9_renderer)(void);

typedef int   (WINAPI *PFN_wglChoosePixelFormat)(HDC, const PIXELFORMATDESCRIPTOR *);
typedef int   (WINAPI *PFN_wglDescribePixelFormat)(HDC, int, UINT, LPPIXELFORMATDESCRIPTOR);
typedef int   (WINAPI *PFN_wglGetPixelFormat)(HDC);
typedef BOOL  (WINAPI *PFN_wglSetPixelFormat)(HDC, int, const PIXELFORMATDESCRIPTOR *);
typedef HGLRC (WINAPI *PFN_wglCreateContext)(HDC);
typedef BOOL  (WINAPI *PFN_wglMakeCurrent)(HDC, HGLRC);
typedef BOOL  (WINAPI *PFN_wglDeleteContext)(HGLRC);
typedef HGLRC (WINAPI *PFN_wglGetCurrentContext)(void);
typedef HDC   (WINAPI *PFN_wglGetCurrentDC)(void);
typedef BOOL  (WINAPI *PFN_wglSwapBuffers)(HDC);

typedef void  (APIENTRY *PFN_glViewport)(GLint, GLint, GLsizei, GLsizei);
typedef void  (APIENTRY *PFN_glMatrixMode)(GLenum);
typedef void  (APIENTRY *PFN_glLoadIdentity)(void);
typedef void  (APIENTRY *PFN_glFrustum)(GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble);
typedef void  (APIENTRY *PFN_glTranslatef)(GLfloat, GLfloat, GLfloat);
typedef void  (APIENTRY *PFN_glRotatef)(GLfloat, GLfloat, GLfloat, GLfloat);
typedef void  (APIENTRY *PFN_glClearColor)(GLclampf, GLclampf, GLclampf, GLclampf);
typedef void  (APIENTRY *PFN_glClearDepth)(GLclampd);
typedef void  (APIENTRY *PFN_glClear)(GLbitfield);
typedef void  (APIENTRY *PFN_glEnable)(GLenum);
typedef void  (APIENTRY *PFN_glDisable)(GLenum);
typedef void  (APIENTRY *PFN_glDepthFunc)(GLenum);
typedef void  (APIENTRY *PFN_glDepthMask)(GLboolean);
typedef void  (APIENTRY *PFN_glCullFace)(GLenum);
typedef void  (APIENTRY *PFN_glFrontFace)(GLenum);
typedef void  (APIENTRY *PFN_glShadeModel)(GLenum);
typedef void  (APIENTRY *PFN_glGenTextures)(GLsizei, GLuint *);
typedef void  (APIENTRY *PFN_glBindTexture)(GLenum, GLuint);
typedef void  (APIENTRY *PFN_glDeleteTextures)(GLsizei, const GLuint *);
typedef void  (APIENTRY *PFN_glTexParameteri)(GLenum, GLenum, GLint);
typedef void  (APIENTRY *PFN_glTexEnvi)(GLenum, GLenum, GLint);
typedef void  (APIENTRY *PFN_glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei,
                                           GLint, GLenum, GLenum, const GLvoid *);
typedef void  (APIENTRY *PFN_glPixelStorei)(GLenum, GLint);
typedef void  (APIENTRY *PFN_glBegin)(GLenum);
typedef void  (APIENTRY *PFN_glEnd)(void);
typedef void  (APIENTRY *PFN_glColor4ub)(GLubyte, GLubyte, GLubyte, GLubyte);
typedef void  (APIENTRY *PFN_glTexCoord2f)(GLfloat, GLfloat);
typedef void  (APIENTRY *PFN_glVertex3f)(GLfloat, GLfloat, GLfloat);
typedef void  (APIENTRY *PFN_glReadBuffer)(GLenum);
typedef void  (APIENTRY *PFN_glReadPixels)(GLint, GLint, GLsizei, GLsizei,
                                           GLenum, GLenum, GLvoid *);
typedef void  (APIENTRY *PFN_glFinish)(void);
typedef GLenum (APIENTRY *PFN_glGetError)(void);
typedef const GLubyte *(APIENTRY *PFN_glGetString)(GLenum);
typedef void  (APIENTRY *PFN_glGetIntegerv)(GLenum, GLint *);

typedef struct {
    PFN_g9_renderer            g9_renderer;

    PFN_wglChoosePixelFormat   wglChoosePixelFormat;
    PFN_wglDescribePixelFormat wglDescribePixelFormat;
    PFN_wglGetPixelFormat      wglGetPixelFormat;
    PFN_wglSetPixelFormat      wglSetPixelFormat;
    PFN_wglCreateContext       wglCreateContext;
    PFN_wglMakeCurrent         wglMakeCurrent;
    PFN_wglDeleteContext       wglDeleteContext;
    PFN_wglGetCurrentContext   wglGetCurrentContext;
    PFN_wglGetCurrentDC        wglGetCurrentDC;
    PFN_wglSwapBuffers         wglSwapBuffers;

    PFN_glViewport             glViewport;
    PFN_glMatrixMode           glMatrixMode;
    PFN_glLoadIdentity         glLoadIdentity;
    PFN_glFrustum              glFrustum;
    PFN_glTranslatef           glTranslatef;
    PFN_glRotatef              glRotatef;
    PFN_glClearColor           glClearColor;
    PFN_glClearDepth           glClearDepth;
    PFN_glClear                glClear;
    PFN_glEnable               glEnable;
    PFN_glDisable              glDisable;
    PFN_glDepthFunc            glDepthFunc;
    PFN_glDepthMask            glDepthMask;
    PFN_glCullFace             glCullFace;
    PFN_glFrontFace            glFrontFace;
    PFN_glShadeModel           glShadeModel;
    PFN_glGenTextures          glGenTextures;
    PFN_glBindTexture          glBindTexture;
    PFN_glDeleteTextures       glDeleteTextures;
    PFN_glTexParameteri        glTexParameteri;
    PFN_glTexEnvi              glTexEnvi;
    PFN_glTexImage2D           glTexImage2D;
    PFN_glPixelStorei          glPixelStorei;
    PFN_glBegin                glBegin;
    PFN_glEnd                  glEnd;
    PFN_glColor4ub             glColor4ub;
    PFN_glTexCoord2f           glTexCoord2f;
    PFN_glVertex3f             glVertex3f;
    PFN_glReadBuffer           glReadBuffer;
    PFN_glReadPixels           glReadPixels;
    PFN_glFinish               glFinish;
    PFN_glGetError             glGetError;
    PFN_glGetString            glGetString;
    PFN_glGetIntegerv          glGetIntegerv;
} LocalGlApi;

typedef struct {
    GLint x;
    GLint y;
    unsigned char exp_a[3];
    unsigned char exp_b[3];
    int must_change;
} ProbeSpec;

/* 8 independent readback probes (OpenGL bottom-left coordinates on 320x240):
 * - 2 background corners confirm clear color and partial geometry coverage.
 * - 4 near-cube quadrants prove perspective projection, 2D texture mapping,
 *   3D rotation, and Z-buffer rejection of the wider far slab drawn second.
 * - 2 far-slab wings prove the second textured rotating 3D object renders
 *   and flips cleanly across Pose A (0 deg) vs Pose B (90 deg / 180 deg). */
static const ProbeSpec g_probes[BENCH_PROBE_COUNT] = {
    {  10,  10, {  16u,  32u,  48u }, {  16u,  32u,  48u }, 0 },
    { 310, 230, {  16u,  32u,  48u }, {  16u,  32u,  48u }, 0 },
    { 138,  88, { 232u,  40u,  40u }, { 232u, 208u,  32u }, 1 },
    { 186,  93, {  40u, 216u,  56u }, {  48u,  80u, 232u }, 1 },
    { 133, 146, {  48u,  80u, 232u }, {  40u, 216u,  56u }, 1 },
    { 182, 152, { 232u, 208u,  32u }, { 232u,  40u,  40u }, 1 },
    {  75, 120, {  32u, 208u, 216u }, { 216u,  48u, 192u }, 1 },
    { 245, 120, { 216u,  48u, 192u }, {  32u, 208u, 216u }, 1 }
};

/* Non-zero initialized writable word guarantees non-zero PE32 BaseOfData. */
static volatile DWORD g_data_anchor = 0x42454E43u;

/* Static BSS buffers keep stack frames small (< 4 KiB, no __chkstk_ms). */
static LocalGlApi g_gl;
static MODULEENTRY32 g_me;
static char g_path_buf[MAX_PATH];
static char g_prev_env[64];
static unsigned char g_tex_near[BENCH_TEX_SIZE * BENCH_TEX_SIZE * 4];
static unsigned char g_tex_far[BENCH_TEX_SIZE * BENCH_TEX_SIZE * 4];
static unsigned char g_pose_a_rgb[BENCH_PROBE_COUNT][3];
static unsigned char g_pose_b_rgb[BENCH_PROBE_COUNT][3];
static volatile int g_window_closed;

/* --- Freestanding memory & ASCII helpers (no CRT, no implicit builtins) --- */

static void zero_bytes(void *dst, DWORD len) {
    volatile unsigned char *p = (volatile unsigned char *)dst;
    while (len--) {
        *p++ = 0u;
    }
}

static char to_lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int is_hspace(char c) {
    return (c == ' ' || c == '\t');
}

static int str_eq_exact(const char *a, const char *b) {
    if (!a || !b) {
        return 0;
    }
    while (*a && *b) {
        if (*a != *b) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int str_eq_ci(const char *a, const char *b) {
    if (!a || !b) {
        return 0;
    }
    while (*a && *b) {
        if (to_lower_ascii(*a) != to_lower_ascii(*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static const char *strip_nt_path_prefix(const char *p) {
    if ((p[0] == '\\' && p[1] == '?' && p[2] == '?' && p[3] == '\\') ||
        (p[0] == '\\' && p[1] == '\\' && p[2] == '?' && p[3] == '\\')) {
        return p + 4;
    }
    return p;
}

static const char *path_basename(const char *p) {
    const char *base = p;
    while (*p) {
        if (*p == '\\' || *p == '/') {
            base = p + 1;
        }
        p++;
    }
    return base;
}

static DWORD append_str(char *dst, DWORD cap, DWORD pos, const char *src) {
    while (*src && pos + 1u < cap) {
        dst[pos++] = *src++;
    }
    if (cap > 0u) {
        dst[pos] = '\0';
    }
    return pos;
}

static DWORD append_u32(char *dst, DWORD cap, DWORD pos, DWORD val) {
    char rev[12];
    DWORD n = 0u;
    if (val == 0u) {
        if (pos + 1u < cap) {
            dst[pos++] = '0';
            dst[pos] = '\0';
        }
        return pos;
    }
    while (val > 0u && n < 10u) {
        rev[n++] = (char)('0' + (val % 10u));
        val /= 10u;
    }
    while (n > 0u && pos + 1u < cap) {
        dst[pos++] = rev[--n];
    }
    if (cap > 0u) {
        dst[pos] = '\0';
    }
    return pos;
}

/* --- Allowlisted numeric-only stdout helpers --- */

static void out_raw(const char *buf, DWORD len) {
    HANDLE hOut;
    DWORD written = 0u;
    if (len == 0u) {
        return;
    }
    hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != NULL && hOut != INVALID_HANDLE_VALUE) {
        WriteFile(hOut, buf, len, &written, NULL);
    }
}

static void out_kv_u32(const char *key, DWORD val) {
    char line[64];
    DWORD n = 0u;
    n = append_str(line, (DWORD)sizeof(line), n, key);
    n = append_str(line, (DWORD)sizeof(line), n, "=");
    n = append_u32(line, (DWORD)sizeof(line), n, val);
    n = append_str(line, (DWORD)sizeof(line), n, "\r\n");
    out_raw(line, n);
}

/* --- Strict CLI parsing: accept only empty args or single "/trace" --- */

static int parse_args(int *out_trace) {
    const char *p = GetCommandLineA();
    const char *tok;
    DWORD len = 0u;
    *out_trace = 0;

    if (!p) {
        return 1;
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            p++;
        }
        if (*p == '"') {
            p++;
        }
    } else {
        while (*p && !is_hspace(*p)) {
            p++;
        }
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (*p == '\0') {
        return 1;
    }
    tok = p;
    while (*p && !is_hspace(*p)) {
        p++;
        len++;
    }
    while (is_hspace(*p)) {
        p++;
    }
    if (*p != '\0') {
        return 0;
    }
    if (len == 6u &&
        tok[0] == '/' &&
        to_lower_ascii(tok[1]) == 't' &&
        to_lower_ascii(tok[2]) == 'r' &&
        to_lower_ascii(tok[3]) == 'a' &&
        to_lower_ascii(tok[4]) == 'c' &&
        to_lower_ascii(tok[5]) == 'e') {
        *out_trace = 1;
        return 1;
    }
    return 0;
}

/* --- Pure 32-bit shift-subtract QPC -> ms conversion (zero libgcc) --- */

static void u64_divmod(DWORD n_hi, DWORD n_lo, DWORD d_hi, DWORD d_lo,
                       DWORD *q_hi, DWORD *q_lo, DWORD *r_hi, DWORD *r_lo) {
    DWORD rh = 0u, rl = 0u;
    DWORD qh = 0u, ql = 0u;
    int i;

    for (i = 63; i >= 0; i--) {
        DWORD bit = (i >= 32) ? ((n_hi >> (i - 32)) & 1u)
                              : ((n_lo >> i) & 1u);
        rh = (rh << 1) | (rl >> 31);
        rl = (rl << 1) | bit;
        if (rh > d_hi || (rh == d_hi && rl >= d_lo)) {
            DWORD borrow = (rl < d_lo) ? 1u : 0u;
            rl -= d_lo;
            rh -= d_hi + borrow;
            if (i >= 32) {
                qh |= (1u << (i - 32));
            } else {
                ql |= (1u << i);
            }
        }
    }
    *q_hi = qh;
    *q_lo = ql;
    *r_hi = rh;
    *r_lo = rl;
}

static void u96_add_u96(DWORD *a2, DWORD *a1, DWORD *a0,
                        DWORD b2, DWORD b1, DWORD b0) {
    DWORD s0 = *a0 + b0;
    DWORD c0 = (s0 < *a0) ? 1u : 0u;
    DWORD t1 = *a1 + b1;
    DWORD c1a = (t1 < *a1) ? 1u : 0u;
    DWORD s1 = t1 + c0;
    DWORD c1b = (s1 < t1) ? 1u : 0u;
    DWORD s2 = *a2 + b2 + c1a + c1b;
    *a0 = s0;
    *a1 = s1;
    *a2 = s2;
}

static void u96_shl1(DWORD *a2, DWORD *a1, DWORD *a0) {
    *a2 = (*a2 << 1) | (*a1 >> 31);
    *a1 = (*a1 << 1) | (*a0 >> 31);
    *a0 = (*a0 << 1);
}

static DWORD u96_div_u64_small(DWORD n2, DWORD n1, DWORD n0,
                               DWORD d_hi, DWORD d_lo) {
    DWORD r2 = 0u, r1 = 0u, r0 = 0u;
    DWORD q_lo = 0u;
    int i;

    for (i = 95; i >= 0; i--) {
        DWORD bit;
        if (i >= 64) {
            bit = (n2 >> (i - 64)) & 1u;
        } else if (i >= 32) {
            bit = (n1 >> (i - 32)) & 1u;
        } else {
            bit = (n0 >> i) & 1u;
        }
        r2 = (r2 << 1) | (r1 >> 31);
        r1 = (r1 << 1) | (r0 >> 31);
        r0 = (r0 << 1) | bit;

        if (r2 > 0u || r1 > d_hi || (r1 == d_hi && r0 >= d_lo)) {
            DWORD b0 = (r0 < d_lo) ? 1u : 0u;
            DWORD nr0 = r0 - d_lo;
            DWORD sub1 = d_hi + b0;
            DWORD b1a = (sub1 < d_hi) ? 1u : 0u;
            DWORD b1b = (r1 < sub1) ? 1u : 0u;
            DWORD nr1 = r1 - sub1;
            r0 = nr0;
            r1 = nr1;
            r2 -= (b1a + b1b);
            if (i < 32) {
                q_lo |= (1u << i);
            }
        }
    }
    return q_lo;
}

/* Returns RC_OK, RC_QPC_BAD_DELTA, or RC_ELAPSED_OVERFLOW. */
static int qpc_delta_to_ms(const LARGE_INTEGER *t0,
                           const LARGE_INTEGER *t1,
                           const LARGE_INTEGER *freq,
                           DWORD *out_ms) {
    DWORD d_lo, d_hi, borrow;
    DWORD f_hi, f_lo;
    DWORD q_hi = 0u, q_lo = 0u, r_hi = 0u, r_lo = 0u;
    DWORD w2 = 0u, w1 = 0u, w0 = 0u;
    DWORD s2 = 0u, s1, s0;
    DWORD half_hi, half_lo;
    DWORD rem_ms;
    DWORD total_ms;
    unsigned k;

    if (freq->HighPart < 0 || (freq->HighPart == 0 && freq->LowPart == 0u)) {
        return RC_QPC_FAIL;
    }
    if (t1->HighPart < t0->HighPart ||
        (t1->HighPart == t0->HighPart && t1->LowPart <= t0->LowPart)) {
        return RC_QPC_BAD_DELTA;
    }

    borrow = (t1->LowPart < t0->LowPart) ? 1u : 0u;
    d_lo = t1->LowPart - t0->LowPart;
    d_hi = (DWORD)t1->HighPart - (DWORD)t0->HighPart - borrow;
    f_hi = (DWORD)freq->HighPart;
    f_lo = freq->LowPart;

    u64_divmod(d_hi, d_lo, f_hi, f_lo, &q_hi, &q_lo, &r_hi, &r_lo);
    if (q_hi != 0u || q_lo >= 1000u) {
        return RC_ELAPSED_OVERFLOW;
    }

    /* Compute w = r * 1000 + (freq >> 1) in 96-bit unsigned integer arithmetic. */
    s1 = r_hi;
    s0 = r_lo;
    for (k = 0u; k < 10u; k++) {
        if ((1000u & (1u << k)) != 0u) {
            u96_add_u96(&w2, &w1, &w0, s2, s1, s0);
        }
        u96_shl1(&s2, &s1, &s0);
    }
    half_hi = f_hi >> 1;
    half_lo = (f_hi << 31) | (f_lo >> 1);
    u96_add_u96(&w2, &w1, &w0, 0u, half_hi, half_lo);

    rem_ms = u96_div_u64_small(w2, w1, w0, f_hi, f_lo);
    total_ms = q_lo * 1000u + rem_ms;
    if (total_ms > BENCH_MAX_ELAPSED_MS) {
        return RC_ELAPSED_OVERFLOW;
    }
    if (total_ms == 0u) {
        total_ms = 1u;
    }
    *out_ms = total_ms;
    return RC_OK;
}

/* --- File, trace, and bridge helpers --- */

static int file_exists_regular(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) &&
           ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0u);
}

static int dir_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) &&
           ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0u);
}

static int path_is_absent(const char *path) {
    DWORD attr;
    SetLastError(0u);
    attr = GetFileAttributesA(path);
    if (attr != INVALID_FILE_ATTRIBUTES) {
        return 0;
    }
    return GetLastError() == ERROR_FILE_NOT_FOUND;
}

static int probe_bridge(int require_idle, int *out_rc) {
    HANDLE dev;
    GXP_INFO info;
    GXP_GPU_REQ_HDR req;
    GXP_GPU_PROBE_RESP resp;
    DWORD bytes = 0u;

    dev = CreateFileA(GXP_PATH,
                      GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL,
                      OPEN_EXISTING,
                      0u,
                      NULL);
    if (dev == INVALID_HANDLE_VALUE) {
        *out_rc = RC_NO_BRIDGE;
        return 0;
    }

    zero_bytes(&info, (DWORD)sizeof(info));
    if (!DeviceIoControl(dev, (DWORD)GXP_IOCTL_INFO,
                         NULL, 0u, &info, (DWORD)sizeof(info),
                         &bytes, NULL) ||
        bytes != (DWORD)sizeof(info) ||
        info.version != GXP_VERSION ||
        info.size != (ULONG)sizeof(info) ||
        (info.capabilities & GXP_CAP_GPU) == 0u) {
        CloseHandle(dev);
        *out_rc = RC_NO_GPU_CAP;
        return 0;
    }

    zero_bytes(&req, (DWORD)sizeof(req));
    zero_bytes(&resp, (DWORD)sizeof(resp));
    req.version = GXP_GPU_ABI_VERSION;
    req.op = GXP_GPU_OP_PROBE;
    bytes = 0u;
    if (!DeviceIoControl(dev, (DWORD)GXP_IOCTL_GPU,
                         &req, (DWORD)sizeof(req),
                         &resp, (DWORD)sizeof(resp),
                         &bytes, NULL) ||
        bytes != (DWORD)sizeof(resp) ||
        resp.version != GXP_GPU_ABI_VERSION ||
        (resp.flags & GXP_GPU_PROBE_MAGIC_OK) == 0u ||
        (resp.flags & GXP_GPU_PROBE_COMPARATOR) != 0u ||
        (resp.flags & GXP_GPU_PROBE_HW_T6031) == 0u) {
        CloseHandle(dev);
        *out_rc = RC_GPU_NOT_READY;
        return 0;
    }

    CloseHandle(dev);
    if (require_idle && (resp.flags & GXP_GPU_PROBE_SESSION_OPEN) != 0u) {
        *out_rc = RC_GPU_BUSY;
        return 0;
    }
    *out_rc = RC_OK;
    return 1;
}

/* Exact desktop.c report format: "GXPN5V1 <key>=<0..99>\r\n" via CREATE_NEW. */
static int write_trace_code(const char *path, const char *key, DWORD code) {
    char line[64];
    DWORD n = 0u;
    DWORD written = 0u;
    HANDLE file;
    int ok;

    if (code > 99u) {
        return 0;
    }
    n = append_str(line, (DWORD)sizeof(line), n, "GXPN5V1 ");
    n = append_str(line, (DWORD)sizeof(line), n, key);
    n = append_str(line, (DWORD)sizeof(line), n, "=");
    n = append_u32(line, (DWORD)sizeof(line), n, code);
    n = append_str(line, (DWORD)sizeof(line), n, "\r\n");

    file = CreateFileA(path, GENERIC_WRITE, 0u, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return 0;
    }
    ok = (WriteFile(file, line, n, &written, NULL) &&
          written == n &&
          FlushFileBuffers(file)) ? 1 : 0;
    CloseHandle(file);
    return ok;
}

/* --- Dynamic app-local DLL verification & symbol resolution --- */

static void *load_sym(HMODULE hm, const char *name) {
    union {
        FARPROC fp;
        void *vp;
    } u;
    u.fp = GetProcAddress(hm, name);
    return u.vp;
}

#define LOAD_REQ(dst, hm, fn) do { \
    (dst)->fn = (PFN_##fn)load_sym((hm), #fn); \
    if (!(dst)->fn) return 0; \
} while (0)

static int resolve_local_api(HMODULE hGpu, HMODULE hGl, LocalGlApi *api) {
    zero_bytes(api, (DWORD)sizeof(*api));

    LOAD_REQ(api, hGpu, g9_renderer);

    LOAD_REQ(api, hGl, wglChoosePixelFormat);
    LOAD_REQ(api, hGl, wglDescribePixelFormat);
    LOAD_REQ(api, hGl, wglGetPixelFormat);
    LOAD_REQ(api, hGl, wglSetPixelFormat);
    LOAD_REQ(api, hGl, wglCreateContext);
    LOAD_REQ(api, hGl, wglMakeCurrent);
    LOAD_REQ(api, hGl, wglDeleteContext);
    LOAD_REQ(api, hGl, wglGetCurrentContext);
    LOAD_REQ(api, hGl, wglGetCurrentDC);
    LOAD_REQ(api, hGl, wglSwapBuffers);

    LOAD_REQ(api, hGl, glViewport);
    LOAD_REQ(api, hGl, glMatrixMode);
    LOAD_REQ(api, hGl, glLoadIdentity);
    LOAD_REQ(api, hGl, glFrustum);
    LOAD_REQ(api, hGl, glTranslatef);
    LOAD_REQ(api, hGl, glRotatef);
    LOAD_REQ(api, hGl, glClearColor);
    LOAD_REQ(api, hGl, glClearDepth);
    LOAD_REQ(api, hGl, glClear);
    LOAD_REQ(api, hGl, glEnable);
    LOAD_REQ(api, hGl, glDisable);
    LOAD_REQ(api, hGl, glDepthFunc);
    LOAD_REQ(api, hGl, glDepthMask);
    LOAD_REQ(api, hGl, glCullFace);
    LOAD_REQ(api, hGl, glFrontFace);
    LOAD_REQ(api, hGl, glShadeModel);
    LOAD_REQ(api, hGl, glGenTextures);
    LOAD_REQ(api, hGl, glBindTexture);
    LOAD_REQ(api, hGl, glDeleteTextures);
    LOAD_REQ(api, hGl, glTexParameteri);
    LOAD_REQ(api, hGl, glTexEnvi);
    LOAD_REQ(api, hGl, glTexImage2D);
    LOAD_REQ(api, hGl, glPixelStorei);
    LOAD_REQ(api, hGl, glBegin);
    LOAD_REQ(api, hGl, glEnd);
    LOAD_REQ(api, hGl, glColor4ub);
    LOAD_REQ(api, hGl, glTexCoord2f);
    LOAD_REQ(api, hGl, glVertex3f);
    LOAD_REQ(api, hGl, glReadBuffer);
    LOAD_REQ(api, hGl, glReadPixels);
    LOAD_REQ(api, hGl, glFinish);
    LOAD_REQ(api, hGl, glGetError);
    LOAD_REQ(api, hGl, glGetString);
    LOAD_REQ(api, hGl, glGetIntegerv);
    return 1;
}

static int verify_loaded_modules(HMODULE hGpu, HMODULE hGl, int *out_rc) {
    DWORD len;
    HANDLE snap;
    BOOL ok;
    DWORD seen_gpu = 0u;
    DWORD seen_gl = 0u;

    zero_bytes(g_path_buf, (DWORD)sizeof(g_path_buf));
    len = GetModuleFileNameA(hGpu, g_path_buf, (DWORD)sizeof(g_path_buf));
    if (len == 0u || len >= (DWORD)sizeof(g_path_buf) ||
        !str_eq_ci(strip_nt_path_prefix(g_path_buf), LOCAL_GPU_PATH) ||
        GetModuleHandleA("GXPGPU.DLL") != hGpu) {
        *out_rc = RC_WRONG_GPU_PATH;
        return 0;
    }

    zero_bytes(g_path_buf, (DWORD)sizeof(g_path_buf));
    len = GetModuleFileNameA(hGl, g_path_buf, (DWORD)sizeof(g_path_buf));
    if (len == 0u || len >= (DWORD)sizeof(g_path_buf) ||
        !str_eq_ci(strip_nt_path_prefix(g_path_buf), LOCAL_GL_PATH) ||
        GetModuleHandleA("OPENGL32.DLL") != hGl) {
        *out_rc = RC_WRONG_GL_PATH;
        return 0;
    }

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) {
        *out_rc = RC_WRONG_GL_PATH;
        return 0;
    }

    zero_bytes(&g_me, (DWORD)sizeof(g_me));
    g_me.dwSize = (DWORD)sizeof(g_me);
    for (ok = Module32First(snap, &g_me); ok; ok = Module32Next(snap, &g_me)) {
        const char *full;
        const char *base;
        g_me.szModule[MAX_MODULE_NAME32] = '\0';
        g_me.szExePath[MAX_PATH - 1] = '\0';
        full = strip_nt_path_prefix(g_me.szExePath);
        base = path_basename(full);

        if (str_eq_ci(g_me.szModule, "GXPGPU.DLL") || str_eq_ci(base, "GXPGPU.DLL")) {
            if (!str_eq_ci(full, LOCAL_GPU_PATH)) {
                CloseHandle(snap);
                *out_rc = RC_WRONG_GPU_PATH;
                return 0;
            }
            seen_gpu++;
        } else if (str_eq_ci(g_me.szModule, "OPENGL32.DLL") || str_eq_ci(base, "OPENGL32.DLL")) {
            if (!str_eq_ci(full, LOCAL_GL_PATH)) {
                CloseHandle(snap);
                *out_rc = RC_WRONG_GL_PATH;
                return 0;
            }
            seen_gl++;
        }

        zero_bytes(&g_me, (DWORD)sizeof(g_me));
        g_me.dwSize = (DWORD)sizeof(g_me);
    }
    CloseHandle(snap);

    if (seen_gpu != 1u) {
        *out_rc = RC_WRONG_GPU_PATH;
        return 0;
    }
    if (seen_gl != 1u) {
        *out_rc = RC_WRONG_GL_PATH;
        return 0;
    }
    *out_rc = RC_OK;
    return 1;
}

/* --- Visible 320x240 Win32 window helpers --- */

static LRESULT CALLBACK bench_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_CLOSE) {
        g_window_closed = 1;
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void pump_messages(HWND hwnd, int limit) {
    MSG msg;
    int i;
    for (i = 0; i < limit && PeekMessageA(&msg, hwnd, 0u, 0u, PM_REMOVE); i++) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

static int check_window_visible_dc(HWND hwnd, HDC hdc) {
    RECT rc, clip;
    int clip_type;

    if (g_window_closed || !hwnd || !hdc ||
        !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return 0;
    }
    zero_bytes(&rc, (DWORD)sizeof(rc));
    if (!GetClientRect(hwnd, &rc) ||
        (rc.right - rc.left) != BENCH_W ||
        (rc.bottom - rc.top) != BENCH_H) {
        return 0;
    }
    if (GetObjectType(hdc) != OBJ_DC) {
        return 0;
    }
    zero_bytes(&clip, (DWORD)sizeof(clip));
    clip_type = GetClipBox(hdc, &clip);
    if (clip_type == ERROR || clip_type == NULLREGION) {
        return 0;
    }
    if (!RectVisible(hdc, &rc)) {
        return 0;
    }
    if ((clip.right - clip.left) < (BENCH_W / 2) ||
        (clip.bottom - clip.top) < (BENCH_H / 2)) {
        return 0;
    }
    return 1;
}

/* --- OpenGL 1.1 textured rotating 3D scene & verification --- */

static GLenum drain_gl_errors(void) {
    GLenum first = GL_NO_ERROR;
    int i;
    for (i = 0; i < 16; i++) {
        GLenum err = g_gl.glGetError();
        if (err == GL_NO_ERROR) {
            break;
        }
        if (first == GL_NO_ERROR) {
            first = err;
        }
    }
    return first;
}

static void build_textures(void) {
    int y, x;
    for (y = 0; y < BENCH_TEX_SIZE; y++) {
        for (x = 0; x < BENCH_TEX_SIZE; x++) {
            unsigned off = (unsigned)(y * BENCH_TEX_SIZE + x) * 4u;
            unsigned char r, g, b;

            /* tex_near: 4 distinct 8x8 colored quadrants (OpenGL row 0 = v=0) */
            if (y < BENCH_TEX_SIZE / 2) {
                if (x < BENCH_TEX_SIZE / 2) {
                    r = 232u; g =  40u; b =  40u; /* BL: Red */
                } else {
                    r =  40u; g = 216u; b =  56u; /* BR: Green */
                }
            } else {
                if (x < BENCH_TEX_SIZE / 2) {
                    r =  48u; g =  80u; b = 232u; /* TL: Blue */
                } else {
                    r = 232u; g = 208u; b =  32u; /* TR: Yellow */
                }
            }
            g_tex_near[off + 0u] = r;
            g_tex_near[off + 1u] = g;
            g_tex_near[off + 2u] = b;
            g_tex_near[off + 3u] = 255u;

            /* tex_far: crisp left/right Cyan vs Magenta vertical split */
            if (x < BENCH_TEX_SIZE / 2) {
                g_tex_far[off + 0u] =  32u;
                g_tex_far[off + 1u] = 208u;
                g_tex_far[off + 2u] = 216u;
                g_tex_far[off + 3u] = 255u;
            } else {
                g_tex_far[off + 0u] = 216u;
                g_tex_far[off + 1u] =  48u;
                g_tex_far[off + 2u] = 192u;
                g_tex_far[off + 3u] = 255u;
            }
        }
    }
}

static void upload_texture_2d(GLuint tex_id, const unsigned char *rgba) {
    g_gl.glBindTexture(GL_TEXTURE_2D, tex_id);
    g_gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    g_gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    g_gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    g_gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    g_gl.glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    g_gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, BENCH_TEX_SIZE, BENCH_TEX_SIZE,
                      0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

static void emit_quad_ccw(float x0, float y0, float z0, float u0, float v0,
                          float x1, float y1, float z1, float u1, float v1,
                          float x2, float y2, float z2, float u2, float v2,
                          float x3, float y3, float z3, float u3, float v3) {
    g_gl.glTexCoord2f(u0, v0); g_gl.glVertex3f(x0, y0, z0);
    g_gl.glTexCoord2f(u1, v1); g_gl.glVertex3f(x1, y1, z1);
    g_gl.glTexCoord2f(u2, v2); g_gl.glVertex3f(x2, y2, z2);

    g_gl.glTexCoord2f(u0, v0); g_gl.glVertex3f(x0, y0, z0);
    g_gl.glTexCoord2f(u2, v2); g_gl.glVertex3f(x2, y2, z2);
    g_gl.glTexCoord2f(u3, v3); g_gl.glVertex3f(x3, y3, z3);
}

/* Unit cube [-1, +1]^3 with outward CCW faces and rotated UVs across faces. */
static void draw_textured_cube(void) {
    g_gl.glBegin(GL_TRIANGLES);
    g_gl.glColor4ub(255u, 255u, 255u, 255u);

    /* +Z front (visible at angle_y = 0): BL=Red, BR=Green, TL=Blue, TR=Yellow */
    emit_quad_ccw(-1.0f, -1.0f,  1.0f, 0.0f, 0.0f,
                   1.0f, -1.0f,  1.0f, 1.0f, 0.0f,
                   1.0f,  1.0f,  1.0f, 1.0f, 1.0f,
                  -1.0f,  1.0f,  1.0f, 0.0f, 1.0f);

    /* -X left (rotates to +Z front at angle_y = +90): 180-deg rotated UVs ->
     * BL=Yellow, BR=Blue, TL=Green, TR=Red (every quadrant distinct from +Z). */
    emit_quad_ccw(-1.0f, -1.0f, -1.0f, 1.0f, 1.0f,
                  -1.0f, -1.0f,  1.0f, 0.0f, 1.0f,
                  -1.0f,  1.0f,  1.0f, 0.0f, 0.0f,
                  -1.0f,  1.0f, -1.0f, 1.0f, 0.0f);

    /* -Z back */
    emit_quad_ccw( 1.0f, -1.0f, -1.0f, 0.0f, 1.0f,
                  -1.0f, -1.0f, -1.0f, 0.0f, 0.0f,
                  -1.0f,  1.0f, -1.0f, 1.0f, 0.0f,
                   1.0f,  1.0f, -1.0f, 1.0f, 1.0f);

    /* +X right */
    emit_quad_ccw( 1.0f, -1.0f,  1.0f, 1.0f, 0.0f,
                   1.0f, -1.0f, -1.0f, 1.0f, 1.0f,
                   1.0f,  1.0f, -1.0f, 0.0f, 1.0f,
                   1.0f,  1.0f,  1.0f, 0.0f, 0.0f);

    /* +Y top */
    emit_quad_ccw(-1.0f,  1.0f,  1.0f, 0.0f, 0.0f,
                   1.0f,  1.0f,  1.0f, 1.0f, 0.0f,
                   1.0f,  1.0f, -1.0f, 1.0f, 1.0f,
                  -1.0f,  1.0f, -1.0f, 0.0f, 1.0f);

    /* -Y bottom */
    emit_quad_ccw(-1.0f, -1.0f, -1.0f, 0.0f, 0.0f,
                   1.0f, -1.0f, -1.0f, 1.0f, 0.0f,
                   1.0f, -1.0f,  1.0f, 1.0f, 1.0f,
                  -1.0f, -1.0f,  1.0f, 0.0f, 1.0f);

    g_gl.glEnd();
}

/* Far 3D slab [-4.5, +4.5] x [-2.4, +2.4] x [-0.4, +0.4] drawn AFTER near cube. */
static void draw_textured_slab(void) {
    const float hx = 4.5f;
    const float hy = 2.4f;
    const float hz = 0.4f;

    g_gl.glBegin(GL_TRIANGLES);
    g_gl.glColor4ub(255u, 255u, 255u, 255u);

    /* +Z front */
    emit_quad_ccw(-hx, -hy,  hz, 0.0f, 0.0f,
                   hx, -hy,  hz, 1.0f, 0.0f,
                   hx,  hy,  hz, 1.0f, 1.0f,
                  -hx,  hy,  hz, 0.0f, 1.0f);

    /* -Z back */
    emit_quad_ccw( hx, -hy, -hz, 0.0f, 0.0f,
                  -hx, -hy, -hz, 1.0f, 0.0f,
                  -hx,  hy, -hz, 1.0f, 1.0f,
                   hx,  hy, -hz, 0.0f, 1.0f);

    /* -X left */
    emit_quad_ccw(-hx, -hy, -hz, 0.0f, 0.0f,
                  -hx, -hy,  hz, 0.4f, 0.0f,
                  -hx,  hy,  hz, 0.4f, 1.0f,
                  -hx,  hy, -hz, 0.0f, 1.0f);

    /* +X right */
    emit_quad_ccw( hx, -hy,  hz, 0.6f, 0.0f,
                   hx, -hy, -hz, 1.0f, 0.0f,
                   hx,  hy, -hz, 1.0f, 1.0f,
                   hx,  hy,  hz, 0.6f, 1.0f);

    /* +Y top */
    emit_quad_ccw(-hx,  hy,  hz, 0.0f, 0.0f,
                   hx,  hy,  hz, 1.0f, 0.0f,
                   hx,  hy, -hz, 1.0f, 1.0f,
                  -hx,  hy, -hz, 0.0f, 1.0f);

    /* -Y bottom */
    emit_quad_ccw(-hx, -hy, -hz, 0.0f, 0.0f,
                   hx, -hy, -hz, 1.0f, 0.0f,
                   hx, -hy,  hz, 1.0f, 1.0f,
                  -hx, -hy,  hz, 0.0f, 1.0f);

    g_gl.glEnd();
}

/* Closed 3D square pyramid (6 CCW triangles) positioned away from probes. */
static void draw_textured_pyramid(void) {
    const float r = 0.4f;
    const float yb = -0.3f;
    const float yt = 0.4f;

    g_gl.glBegin(GL_TRIANGLES);
    g_gl.glColor4ub(255u, 255u, 255u, 255u);

    /* +Z side */
    g_gl.glTexCoord2f(0.0f, 0.0f); g_gl.glVertex3f(-r, yb,  r);
    g_gl.glTexCoord2f(1.0f, 0.0f); g_gl.glVertex3f( r, yb,  r);
    g_gl.glTexCoord2f(0.5f, 1.0f); g_gl.glVertex3f(0.0f, yt, 0.0f);

    /* +X side */
    g_gl.glTexCoord2f(0.0f, 0.0f); g_gl.glVertex3f( r, yb,  r);
    g_gl.glTexCoord2f(1.0f, 0.0f); g_gl.glVertex3f( r, yb, -r);
    g_gl.glTexCoord2f(0.5f, 1.0f); g_gl.glVertex3f(0.0f, yt, 0.0f);

    /* -Z side */
    g_gl.glTexCoord2f(0.0f, 0.0f); g_gl.glVertex3f( r, yb, -r);
    g_gl.glTexCoord2f(1.0f, 0.0f); g_gl.glVertex3f(-r, yb, -r);
    g_gl.glTexCoord2f(0.5f, 1.0f); g_gl.glVertex3f(0.0f, yt, 0.0f);

    /* -X side */
    g_gl.glTexCoord2f(0.0f, 0.0f); g_gl.glVertex3f(-r, yb, -r);
    g_gl.glTexCoord2f(1.0f, 0.0f); g_gl.glVertex3f(-r, yb,  r);
    g_gl.glTexCoord2f(0.5f, 1.0f); g_gl.glVertex3f(0.0f, yt, 0.0f);

    /* -Y base */
    emit_quad_ccw(-r, yb, -r, 0.0f, 0.0f,
                   r, yb, -r, 1.0f, 0.0f,
                   r, yb,  r, 1.0f, 1.0f,
                  -r, yb,  r, 0.0f, 1.0f);

    g_gl.glEnd();
}

static void render_scene_frame(GLuint tex_near, GLuint tex_far,
                               float angle_y, float angle_x, float back_angle) {
    g_gl.glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    g_gl.glMatrixMode(GL_MODELVIEW);

    /* 1. Near rotating 3D cube (drawn FIRST at z = -4.0). */
    g_gl.glBindTexture(GL_TEXTURE_2D, tex_near);
    g_gl.glLoadIdentity();
    g_gl.glTranslatef(0.0f, 0.0f, -4.0f);
    g_gl.glRotatef(angle_y, 0.0f, 1.0f, 0.0f);
    g_gl.glRotatef(angle_x, 1.0f, 0.0f, 0.0f);
    draw_textured_cube();

    /* 2. Far counter-rotating 3D slab (drawn SECOND at z = -7.0).
     * Requires working GL_LESS depth rejection to avoid overwriting the cube. */
    g_gl.glBindTexture(GL_TEXTURE_2D, tex_far);
    g_gl.glLoadIdentity();
    g_gl.glTranslatef(0.0f, 0.0f, -7.0f);
    g_gl.glRotatef(back_angle, 0.0f, 0.0f, 1.0f);
    draw_textured_slab();

    /* 3. Two flanking rotating 3D pyramids at top/bottom center. */
    g_gl.glBindTexture(GL_TEXTURE_2D, tex_near);
    g_gl.glLoadIdentity();
    g_gl.glTranslatef(0.0f, 2.2f, -5.2f);
    g_gl.glRotatef(angle_y * 2.0f, 0.0f, 1.0f, 0.0f);
    g_gl.glRotatef(angle_x, 1.0f, 0.0f, 0.0f);
    draw_textured_pyramid();

    g_gl.glLoadIdentity();
    g_gl.glTranslatef(0.0f, -2.2f, -5.2f);
    g_gl.glRotatef(-angle_y * 2.0f, 0.0f, 1.0f, 0.0f);
    g_gl.glRotatef(-angle_x, 1.0f, 0.0f, 0.0f);
    draw_textured_pyramid();

    g_gl.glFinish();
}

static unsigned abs_diff_u8(unsigned a, unsigned b) {
    return (a >= b) ? (a - b) : (b - a);
}

static int verify_pose_readback(int is_pose_b, unsigned char out_rgb[BENCH_PROBE_COUNT][3]) {
    unsigned i;
    g_gl.glReadBuffer(GL_BACK);
    g_gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);

    for (i = 0u; i < BENCH_PROBE_COUNT; i++) {
        unsigned char px[4];
        const unsigned char *exp = is_pose_b ? g_probes[i].exp_b : g_probes[i].exp_a;
        px[0] = 0u; px[1] = 0u; px[2] = 0u; px[3] = 0u;
        g_gl.glReadPixels(g_probes[i].x, g_probes[i].y, 1, 1,
                          GL_RGBA, GL_UNSIGNED_BYTE, px);
        if (drain_gl_errors() != GL_NO_ERROR) {
            return RC_GL_ERROR;
        }
        out_rgb[i][0] = px[0];
        out_rgb[i][1] = px[1];
        out_rgb[i][2] = px[2];

        if (abs_diff_u8(px[0], exp[0]) > BENCH_PIXEL_TOL ||
            abs_diff_u8(px[1], exp[1]) > BENCH_PIXEL_TOL ||
            abs_diff_u8(px[2], exp[2]) > BENCH_PIXEL_TOL) {
            return is_pose_b ? RC_READBACK_B : RC_READBACK_A;
        }
    }
    return RC_OK;
}

static int verify_poses_distinct(const unsigned char a[BENCH_PROBE_COUNT][3],
                                 const unsigned char b[BENCH_PROBE_COUNT][3]) {
    unsigned i;
    for (i = 0u; i < BENCH_PROBE_COUNT; i++) {
        if (g_probes[i].must_change) {
            unsigned delta = abs_diff_u8(a[i][0], b[i][0]) +
                             abs_diff_u8(a[i][1], b[i][1]) +
                             abs_diff_u8(a[i][2], b[i][2]);
            if (delta < BENCH_MIN_POSE_DELTA) {
                return 0;
            }
        }
    }
    return 1;
}

/* Present via app-local wglSwapBuffers and require exact 1 visible GDI transfer
 * signal on "GlassXP.GameSwap.1" (with zero pre-existing or duplicate tokens). */
static int present_and_verify_swap(HDC hdc, HANDLE swap_sem) {
    if (WaitForSingleObject(swap_sem, 0u) != WAIT_TIMEOUT) {
        return RC_EXTRA_SWAP;
    }
    if (!g_gl.wglSwapBuffers(hdc)) {
        return RC_SWAP_FAIL;
    }
    if (drain_gl_errors() != GL_NO_ERROR) {
        return RC_GL_ERROR;
    }
    if (WaitForSingleObject(swap_sem, 0u) != WAIT_OBJECT_0) {
        return RC_NO_SWAP_PROOF;
    }
    if (WaitForSingleObject(swap_sem, 0u) != WAIT_TIMEOUT) {
        return RC_EXTRA_SWAP;
    }
    return RC_OK;
}

/* --- Freestanding entry point (cdecl _entry) --- */

void entry(void) {
    GXP_OS_INFO os;
    UINT prev_err_mode;
    int trace_mode = 0;
    int rc = RC_OK;
    int bridge_rc = RC_OK;
    int mod_rc = RC_OK;
    int env_changed = 0;
    int had_prev_env = 0;
    DWORD prev_env_len = 0u;
    HANDLE swap_sem = NULL;
    HANDLE hAckCheck = NULL;
    HMODULE hGpu = NULL;
    HMODULE hGl = NULL;
    HINSTANCE hinst = NULL;
    int class_reg = 0;
    HWND hwnd = NULL;
    HDC hdc = NULL;
    HGLRC hrc = NULL;
    GLuint textures[2];
    int textures_ready = 0;
    DWORD total_start_tick;
    DWORD timed_start_tick;
    DWORD completed_frames = 0u;
    DWORD timed_swaps = 0u;
    DWORD elapsed_ms = 0u;
    DWORD clear_ms = 0u, tick_ms = 0u, first_tick = 0u;
    LARGE_INTEGER first_clear = {0}, last_clear = {0};
    DWORD fps_x100 = 0u;
    DWORD fpshi = 0u, fpsmid = 0u, fpslo = 0u;
    LARGE_INTEGER qpc_freq, t_start, t_end;
    int cleanup_gl_ok = 1;
    int cleanup_dll_ok = 1;

    (void)g_data_anchor;
    g_window_closed = 0;
    textures[0] = 0u;
    textures[1] = 0u;
    prev_err_mode = SetErrorMode(SEM_FAILCRITICALERRORS |
                                 SEM_NOGPFAULTERRORBOX |
                                 SEM_NOOPENFILEERRORBOX);
    total_start_tick = GetTickCount();

    /* NT 5.2 is also used by Server 2003. Require XP x64 under WOW64. */
    gxp_os_query(&os);
    if (!gxp_os_is_supported_exact(&os)) {
        rc = RC_BAD_OS;
        goto cleanup;
    }
    if (!parse_args(&trace_mode)) {
        rc = RC_BAD_ARGS;
        goto cleanup;
    }

    /* 2. In /trace mode, verify C:\GXP exists and no fps*.STA collides. */
    if (trace_mode) {
        if (!dir_exists(TRACE_DIR_PATH)) {
            rc = RC_NO_TRACE_DIR;
            goto cleanup;
        }
        if (!path_is_absent(TRACE_START_PATH) ||
            !path_is_absent(TRACE_END_PATH) ||
            !path_is_absent(TRACE_HI_PATH) ||
            !path_is_absent(TRACE_MID_PATH) ||
            !path_is_absent(TRACE_LO_PATH) ||
            !TRACE_MS_FREE("qpc") || !TRACE_MS_FREE("tick")) {
            rc = RC_TRACE_EXISTS;
            goto cleanup;
        }
    }

    /* 3. Verify live GlassXP bridge and idle T6031 adapter (no comparator). */
    if (!probe_bridge(1, &bridge_rc)) {
        rc = bridge_rc;
        goto cleanup;
    }

    /* 4. Reject pre-existing GameAck event (never create it!) and create
     *    unique named semaphore "GlassXP.GameSwap.1". */
    SetLastError(0u);
    hAckCheck = OpenEventA(SYNCHRONIZE, FALSE, BENCH_SWAP_ACK);
    if (hAckCheck != NULL) {
        CloseHandle(hAckCheck);
        hAckCheck = NULL;
        rc = RC_ACK_EXISTS;
        goto cleanup;
    }
    if (GetLastError() == ERROR_ACCESS_DENIED) {
        rc = RC_ACK_EXISTS;
        goto cleanup;
    }

    SetLastError(0u);
    swap_sem = CreateSemaphoreA(NULL, 0, 0x7fffffffL, BENCH_SWAP_SEM);
    if (swap_sem == NULL) {
        rc = RC_SEM_CREATE;
        goto cleanup;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        rc = RC_SEM_EXISTS;
        goto cleanup;
    }

    /* 5. Set GXP_LAB_SWAP=1 before loading app-local GXPGPU.DLL. */
    zero_bytes(g_prev_env, (DWORD)sizeof(g_prev_env));
    prev_env_len = GetEnvironmentVariableA(BENCH_SWAP_ENV, g_prev_env, (DWORD)sizeof(g_prev_env));
    if (prev_env_len > 0u && prev_env_len < (DWORD)sizeof(g_prev_env)) {
        had_prev_env = 1;
    }
    if (!SetEnvironmentVariableA(BENCH_SWAP_ENV, "1")) {
        rc = RC_ENV_SET;
        goto cleanup;
    }
    env_changed = 1;

    /* 6. Require app-local DLLs in C:\GXP\RENDER with zero fallback. */
    if (!file_exists_regular(LOCAL_GPU_PATH)) {
        rc = RC_NO_LOCAL_GPU;
        goto cleanup;
    }
    if (!file_exists_regular(LOCAL_GL_PATH)) {
        rc = RC_NO_LOCAL_GL;
        goto cleanup;
    }
    if (GetModuleHandleA("OPENGL32.DLL") != NULL ||
        GetModuleHandleA("GXPGPU.DLL") != NULL) {
        rc = RC_DLL_PRELOADED;
        goto cleanup;
    }

    hGpu = LoadLibraryExA(LOCAL_GPU_PATH, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!hGpu) {
        rc = RC_LOAD_GPU;
        goto cleanup;
    }
    hGl = LoadLibraryExA(LOCAL_GL_PATH, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!hGl) {
        rc = RC_LOAD_GL;
        goto cleanup;
    }
    if (!verify_loaded_modules(hGpu, hGl, &mod_rc)) {
        rc = mod_rc;
        goto cleanup;
    }
    if (!resolve_local_api(hGpu, hGl, &g_gl)) {
        rc = RC_MISSING_EXPORTS;
        goto cleanup;
    }

    /* 7. Create a genuine visible 320x240 WGL window and display DC. */
    {
        WNDCLASSA wc;
        RECT wr;
        DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                      WS_CLIPCHILDREN | WS_CLIPSIBLINGS;

        hinst = GetModuleHandleA(NULL);
        zero_bytes(&wc, (DWORD)sizeof(wc));
        wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = bench_wnd_proc;
        wc.hInstance = hinst;
        wc.lpszClassName = BENCH_WND_CLASS;
        if (!RegisterClassA(&wc)) {
            rc = RC_WINDOW;
            goto cleanup;
        }
        class_reg = 1;

        wr.left = 0;
        wr.top = 0;
        wr.right = BENCH_W;
        wr.bottom = BENCH_H;
        if (!AdjustWindowRect(&wr, style, FALSE)) {
            rc = RC_WINDOW;
            goto cleanup;
        }
        hwnd = CreateWindowExA(WS_EX_TOPMOST, BENCH_WND_CLASS, "GlassXP FPS Bench",
                               style | WS_VISIBLE,
                               32, 32, wr.right - wr.left, wr.bottom - wr.top,
                               NULL, NULL, hinst, NULL);
        if (!hwnd) {
            rc = RC_WINDOW;
            goto cleanup;
        }
        ShowWindow(hwnd, SW_SHOWNA);
        UpdateWindow(hwnd);
        pump_messages(hwnd, 64);
        GdiFlush();

        hdc = GetDC(hwnd);
        if (!hdc) {
            rc = RC_WINDOW;
            goto cleanup;
        }
        if (!check_window_visible_dc(hwnd, hdc)) {
            rc = RC_WINDOW_HIDDEN;
            goto cleanup;
        }
    }

    /* 8. Configure pixel format & WGL context strictly through local OPENGL32.DLL. */
    {
        PIXELFORMATDESCRIPTOR req_pfd, got_pfd;
        int pf;
        GLint gl_dbl = 0;
        GLint gl_depth = 0;
        const char *gpu_renderer;
        const char *gl_vendor;
        const char *gl_renderer;
        const char *gl_version;

        if (g_gl.wglGetPixelFormat(hdc) != 0) {
            rc = RC_PIXEL_FORMAT;
            goto cleanup;
        }
        zero_bytes(&req_pfd, (DWORD)sizeof(req_pfd));
        req_pfd.nSize = (WORD)sizeof(req_pfd);
        req_pfd.nVersion = 1;
        req_pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        req_pfd.iPixelType = PFD_TYPE_RGBA;
        req_pfd.cColorBits = 24;
        req_pfd.cDepthBits = 16;
        req_pfd.iLayerType = PFD_MAIN_PLANE;

        pf = g_gl.wglChoosePixelFormat(hdc, &req_pfd);
        zero_bytes(&got_pfd, (DWORD)sizeof(got_pfd));
        got_pfd.nSize = (WORD)sizeof(got_pfd);
        got_pfd.nVersion = 1;
        if (pf <= 0 ||
            g_gl.wglDescribePixelFormat(hdc, pf, (UINT)sizeof(got_pfd), &got_pfd) <= 0 ||
            (got_pfd.dwFlags & (PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER)) !=
                (PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER) ||
            (got_pfd.dwFlags & PFD_GENERIC_FORMAT) != 0u ||
            got_pfd.iPixelType != PFD_TYPE_RGBA ||
            got_pfd.cDepthBits < 16 ||
            !g_gl.wglSetPixelFormat(hdc, pf, &got_pfd) ||
            g_gl.wglGetPixelFormat(hdc) != pf) {
            rc = RC_PIXEL_FORMAT;
            goto cleanup;
        }

        hrc = g_gl.wglCreateContext(hdc);
        if (!hrc || !g_gl.wglMakeCurrent(hdc, hrc) ||
            g_gl.wglGetCurrentContext() != hrc ||
            g_gl.wglGetCurrentDC() != hdc) {
            rc = RC_WGL_CONTEXT;
            goto cleanup;
        }

        g_gl.glGetIntegerv(GL_DOUBLEBUFFER, &gl_dbl);
        g_gl.glGetIntegerv(GL_DEPTH_BITS, &gl_depth);
        if (gl_dbl != 1 || gl_depth < 16) {
            rc = RC_WGL_CONTEXT;
            goto cleanup;
        }

        gpu_renderer = g_gl.g9_renderer();
        gl_vendor = (const char *)g_gl.glGetString(GL_VENDOR);
        gl_renderer = (const char *)g_gl.glGetString(GL_RENDERER);
        gl_version = (const char *)g_gl.glGetString(GL_VERSION);

        if (!str_eq_exact(gpu_renderer, "Apple M3 Max") ||
            !str_eq_exact(gl_renderer, "Apple M3 Max")) {
            rc = RC_BAD_RENDERER;
            goto cleanup;
        }
        if (!str_eq_exact(gl_vendor, "GlassXP") ||
            !gl_version || gl_version[0] == '\0') {
            rc = RC_BAD_VENDOR;
            goto cleanup;
        }
        if (!verify_loaded_modules(hGpu, hGl, &mod_rc)) {
            rc = mod_rc;
            goto cleanup;
        }
    }

    /* 9. Initialize perspective 3D state, depth buffer, culling, and textures. */
    (void)drain_gl_errors();
    g_gl.glViewport(0, 0, BENCH_W, BENCH_H);
    g_gl.glMatrixMode(GL_PROJECTION);
    g_gl.glLoadIdentity();
    g_gl.glFrustum(-1.0, 1.0, -0.75, 0.75, 1.0, 20.0);
    g_gl.glMatrixMode(GL_MODELVIEW);
    g_gl.glLoadIdentity();

    g_gl.glClearColor(16.0f / 255.0f, 32.0f / 255.0f, 48.0f / 255.0f, 1.0f);
    g_gl.glClearDepth(1.0);
    g_gl.glEnable(GL_DEPTH_TEST);
    g_gl.glDepthFunc(GL_LESS);
    g_gl.glDepthMask(GL_TRUE);
    g_gl.glEnable(GL_CULL_FACE);
    g_gl.glCullFace(GL_BACK);
    g_gl.glFrontFace(GL_CCW);
    g_gl.glShadeModel(GL_SMOOTH);
    g_gl.glDisable(GL_BLEND);
    g_gl.glDisable(GL_ALPHA_TEST);
    g_gl.glDisable(GL_LIGHTING);
    g_gl.glDisable(GL_DITHER);
    g_gl.glEnable(GL_TEXTURE_2D);
    g_gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    g_gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);

    build_textures();
    g_gl.glGenTextures(2, textures);
    if (textures[0] == 0u || textures[1] == 0u || drain_gl_errors() != GL_NO_ERROR) {
        rc = RC_GL_ERROR;
        goto cleanup;
    }
    textures_ready = 1;
    upload_texture_2d(textures[0], g_tex_near);
    upload_texture_2d(textures[1], g_tex_far);
    if (drain_gl_errors() != GL_NO_ERROR) {
        rc = RC_GL_ERROR;
        goto cleanup;
    }

    /* 10. Pre-timing Pose A verification (readback outside timing) + warmup. */
    render_scene_frame(textures[0], textures[1], 0.0f, 0.0f, 0.0f);
    if (drain_gl_errors() != GL_NO_ERROR) {
        rc = RC_GL_ERROR;
        goto cleanup;
    }
    rc = verify_pose_readback(0, g_pose_a_rgb);
    if (rc != RC_OK) {
        goto cleanup;
    }
    rc = present_and_verify_swap(hdc, swap_sem);
    if (rc != RC_OK) {
        goto cleanup;
    }

    {
        DWORD w;
        for (w = 1u; w <= BENCH_WARMUP_EXTRA; w++) {
            pump_messages(hwnd, 16);
            if (!check_window_visible_dc(hwnd, hdc)) {
                rc = RC_WINDOW_CLOSED;
                goto cleanup;
            }
            if ((DWORD)(GetTickCount() - total_start_tick) > BENCH_TOTAL_TIMEOUT_MS) {
                rc = RC_TIMEOUT;
                goto cleanup;
            }
            render_scene_frame(textures[0], textures[1],
                               (float)(w * 15u), (float)(w * 9u),
                               -(float)(w * 10u));
            if (drain_gl_errors() != GL_NO_ERROR) {
                rc = RC_GL_ERROR;
                goto cleanup;
            }
            rc = present_and_verify_swap(hdc, swap_sem);
            if (rc != RC_OK) {
                goto cleanup;
            }
        }
    }

    /* 11. Timed 30-frame benchmark measured via QueryPerformanceCounter. */
    zero_bytes(&qpc_freq, (DWORD)sizeof(qpc_freq));
    zero_bytes(&t_start, (DWORD)sizeof(t_start));
    zero_bytes(&t_end, (DWORD)sizeof(t_end));
    if (!QueryPerformanceFrequency(&qpc_freq) ||
        qpc_freq.HighPart < 0 ||
        (qpc_freq.HighPart == 0 && qpc_freq.LowPart == 0u)) {
        rc = RC_QPC_FAIL;
        goto cleanup;
    }
    pump_messages(hwnd, 16);
    if (!check_window_visible_dc(hwnd, hdc)) {
        rc = RC_WINDOW_CLOSED;
        goto cleanup;
    }
    /* Bracket the guest measurement in firmware time. The writes stay
     * outside QPC. Neither marker alone represents a completed trial. */
    if (trace_mode && !write_trace_code(TRACE_START_PATH, "fpsbegin", 0)) {
        rc = RC_TRACE_WRITE;
        goto cleanup;
    }
    if (!QueryPerformanceCounter(&t_start)) {
        rc = RC_QPC_FAIL;
        goto cleanup;
    }
    timed_start_tick = GetTickCount();

    {
        DWORD f;
        for (f = 0u; f < BENCH_FRAMES; f++) {
            int angle_y_i = (int)(f * 12u);
            int angle_x_i = (int)(f * 7u);
            int back_i = -(int)(f * 6u);

            pump_messages(hwnd, 16);
            if (!check_window_visible_dc(hwnd, hdc)) {
                rc = RC_WINDOW_CLOSED;
                goto cleanup;
            }
            /* render_scene_frame starts with glClear. Match its first and
             * last call to the firmware samples without disk I/O here. */
            if (trace_mode && (f == 0u || f + 1u == BENCH_FRAMES)) {
                DWORD now = GetTickCount();
                if (!QueryPerformanceCounter(f ? &last_clear : &first_clear)) {
                    rc = RC_QPC_FAIL;
                    goto cleanup;
                }
                if (f) tick_ms = now - first_tick;
                else first_tick = now;
            }
            render_scene_frame(textures[0], textures[1],
                               (float)angle_y_i, (float)angle_x_i,
                               (float)back_i);
            if (drain_gl_errors() != GL_NO_ERROR) {
                rc = RC_GL_ERROR;
                goto cleanup;
            }
            rc = present_and_verify_swap(hdc, swap_sem);
            if (rc != RC_OK) {
                goto cleanup;
            }
            completed_frames++;
            timed_swaps++;

            if ((DWORD)(GetTickCount() - timed_start_tick) > BENCH_TIMED_TIMEOUT_MS ||
                (DWORD)(GetTickCount() - total_start_tick) > BENCH_TOTAL_TIMEOUT_MS) {
                rc = RC_TIMEOUT;
                goto cleanup;
            }
        }
    }

    if (!QueryPerformanceCounter(&t_end)) {
        rc = RC_QPC_FAIL;
        goto cleanup;
    }
    if (trace_mode && !write_trace_code(TRACE_END_PATH, "fpsend", 0)) {
        rc = RC_TRACE_WRITE;
        goto cleanup;
    }
    rc = qpc_delta_to_ms(&t_start, &t_end, &qpc_freq, &elapsed_ms);
    if (rc == RC_OK && trace_mode) {
        rc = qpc_delta_to_ms(&first_clear, &last_clear, &qpc_freq, &clear_ms);
    }
    if (rc != RC_OK) {
        goto cleanup;
    }

    /* 12. Post-timing Pose B verification (distinct readbacks outside timing). */
    pump_messages(hwnd, 16);
    if (!check_window_visible_dc(hwnd, hdc)) {
        rc = RC_WINDOW_CLOSED;
        goto cleanup;
    }
    if ((DWORD)(GetTickCount() - total_start_tick) > BENCH_TOTAL_TIMEOUT_MS) {
        rc = RC_TIMEOUT;
        goto cleanup;
    }
    render_scene_frame(textures[0], textures[1], 90.0f, 0.0f, 180.0f);
    if (drain_gl_errors() != GL_NO_ERROR) {
        rc = RC_GL_ERROR;
        goto cleanup;
    }
    rc = verify_pose_readback(1, g_pose_b_rgb);
    if (rc != RC_OK) {
        goto cleanup;
    }
    if (!verify_poses_distinct(g_pose_a_rgb, g_pose_b_rgb)) {
        rc = RC_READBACK_STATIC;
        goto cleanup;
    }
    rc = present_and_verify_swap(hdc, swap_sem);
    if (rc != RC_OK) {
        goto cleanup;
    }
    if (!verify_loaded_modules(hGpu, hGl, &mod_rc)) {
        rc = mod_rc;
        goto cleanup;
    }

cleanup:
    /* 13. Deterministic teardown (preserves any earlier failure rc). */
    if (hrc) {
        if (textures_ready) {
            g_gl.glDeleteTextures(2, textures);
            if (drain_gl_errors() != GL_NO_ERROR) {
                cleanup_gl_ok = 0;
            }
            textures_ready = 0;
        }
        if (!g_gl.wglMakeCurrent(NULL, NULL) ||
            g_gl.wglGetCurrentContext() != NULL ||
            g_gl.wglGetCurrentDC() != NULL) {
            cleanup_gl_ok = 0;
        }
        if (!g_gl.wglDeleteContext(hrc)) {
            cleanup_gl_ok = 0;
        }
        hrc = NULL;
    }
    if (hdc && hwnd) {
        ReleaseDC(hwnd, hdc);
        hdc = NULL;
    }
    if (hwnd) {
        DestroyWindow(hwnd);
        pump_messages(NULL, 64);
        hwnd = NULL;
    }
    if (class_reg) {
        UnregisterClassA(BENCH_WND_CLASS, hinst);
        class_reg = 0;
    }
    if (hGl) {
        if (!FreeLibrary(hGl)) {
            cleanup_dll_ok = 0;
        }
        hGl = NULL;
    }
    if (hGpu) {
        if (!FreeLibrary(hGpu)) {
            cleanup_dll_ok = 0;
        }
        hGpu = NULL;
    }
    if (rc == RC_OK &&
        (GetModuleHandleA("OPENGL32.DLL") != NULL ||
         GetModuleHandleA("GXPGPU.DLL") != NULL)) {
        cleanup_dll_ok = 0;
    }
    if (env_changed) {
        SetEnvironmentVariableA(BENCH_SWAP_ENV, had_prev_env ? g_prev_env : NULL);
        env_changed = 0;
    }
    if (swap_sem != NULL) {
        CloseHandle(swap_sem);
        swap_sem = NULL;
    }
    SetErrorMode(prev_err_mode);

    /* 14. Post-teardown checks & optional /trace output strictly on full pass. */
    if (rc == RC_OK) {
        if (!cleanup_gl_ok) {
            rc = RC_CLEANUP_GL;
        } else if (!cleanup_dll_ok) {
            rc = RC_CLEANUP_DLL;
        } else if (!probe_bridge(1, &bridge_rc)) {
            rc = RC_GPU_LEAKED;
        } else if (completed_frames != BENCH_FRAMES || timed_swaps != BENCH_FRAMES) {
            rc = RC_NO_SWAP_PROOF;
        }
    }

    if (rc == RC_OK) {
        fpshi = elapsed_ms / 10000u;
        fpsmid = (elapsed_ms / 100u) % 100u;
        fpslo = elapsed_ms % 100u;
        fps_x100 = (BENCH_FRAMES * 100000u + (elapsed_ms / 2u)) / elapsed_ms;

        if (trace_mode) {
            if (!write_trace_code(TRACE_HI_PATH, "fpshi", fpshi) ||
                !write_trace_code(TRACE_MID_PATH, "fpsmid", fpsmid) ||
                !write_trace_code(TRACE_LO_PATH, "fpslo", fpslo) ||
                !TRACE_MS_WRITE("qpc", clear_ms) || !TRACE_MS_WRITE("tick", tick_ms)) {
                rc = RC_TRACE_WRITE;
            }
        }
    }

    /* 15. Emit allowlisted numeric-only stdout fields and exit deterministically. */
    out_kv_u32("RC", (DWORD)rc);
    out_kv_u32("PASS", (rc == RC_OK) ? 1u : 0u);
    out_kv_u32("FRAMES", completed_frames);
    if (rc == RC_OK) {
        out_kv_u32("WARMUP", BENCH_WARMUP_TOTAL);
    }
    out_kv_u32("SWAPS", timed_swaps);
    if (rc == RC_OK) {
        out_kv_u32("SAMPLES", BENCH_PROBE_COUNT * 2u);
    }
    out_kv_u32("ELAPSED_MS", (rc == RC_OK) ? elapsed_ms : 0u);
    if (rc == RC_OK) {
        out_kv_u32("FPS_X100", fps_x100);
        out_kv_u32("TRACE", trace_mode ? 1u : 0u);
        if (trace_mode) {
            out_kv_u32("FPSHI", fpshi);
            out_kv_u32("FPSMID", fpsmid);
            out_kv_u32("FPSLO", fpslo);
        }
    }

    ExitProcess((UINT)rc);
}
