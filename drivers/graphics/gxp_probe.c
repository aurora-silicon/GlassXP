/* GlassXP NT5 GPU transport probe (GXPGPU.EXE).
 *
 * Freestanding Win32 x86 console probe for Windows 2000 Pro SP4 / XP Pro SP3.
 * - Zero CRT, zero Ring-3 port I/O, zero dialogs.
 * - Default mode is strictly read-only (GXP_IOCTL_INFO + GXP_GPU_OP_PROBE).
 * - Optional /render loads sibling GXPGPU.DLL and verifies bounded 64x64
 *   rendering, pixel readback, and GDI DIBSection presentation.
 *
 * Exit codes:
 *   0 = Live T6031 G9R1 hardware ready (and /render passed if requested)
 *   1 = Unsupported OS or \\.\GlassXP bridge unavailable
 *   2 = Bridge reachable, but live T6031 hardware adapter not ready
 *   3 = /render self-test failed or GXPGPU.DLL unavailable
 *   4 = Standard output write failed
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
#include "../../include/gxp.h"
#include "../../include/gxp_os.h"
#include "gxp_gpu_abi.h"

#include "protocol.h"
#include "g9xgpu.h"


static volatile DWORD g_data_anchor = 0x50524231u;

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
    if (len == 0u)
        return;
    if (h == INVALID_HANDLE_VALUE || h == NULL ||
        !WriteFile(h, s, len, &written, NULL) || written != len) {
        ExitProcess(4u);
    }
}

static int str_eq(const char *a, const char *b) {
    unsigned i = 0u;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return (a[i] == '\0' && b[i] == '\0') ? 1 : 0;
}

static HMODULE load_sibling_dll(const char *leaf) {
    char path[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, path, (DWORD)sizeof(path));
    DWORD leaf_len = (DWORD)lstrlenA(leaf);

    if (len > 0u && len < (DWORD)sizeof(path)) {
        DWORD i = len;
        while (i > 0u && path[i - 1u] != '\\' && path[i - 1u] != '/')
            --i;
        if (i + leaf_len < (DWORD)sizeof(path)) {
            DWORD j;
            for (j = 0u; j <= leaf_len; ++j)
                path[i + j] = leaf[j];
            return LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
    }
    return LoadLibraryA(leaf);
}

static int tok_eq_ci(const char *s, unsigned len, const char *lit) {
    unsigned i = 0u;
    while (lit[i] != '\0') {
        char a, b;
        if (i >= len)
            return 0;
        a = s[i];
        b = lit[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b)
            return 0;
        ++i;
    }
    return (i == len) ? 1 : 0;
}

static void parse_args(int *opt_render) {
    const char *p = GetCommandLineA();
    *opt_render = 0;
    if (!p)
        return;
    if (*p == '"') {
        ++p;
        while (*p && *p != '"') ++p;
        if (*p == '"') ++p;
    } else {
        while (*p && *p != ' ' && *p != '\t') ++p;
    }
    while (*p) {
        const char *tok;
        unsigned len = 0u;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        tok = p;
        while (*p && *p != ' ' && *p != '\t') { ++p; ++len; }
        if (tok_eq_ci(tok, len, "/render") || tok_eq_ci(tok, len, "-render"))
            *opt_render = 1;
    }
}

static const char *adapter_name(ULONG magic, ULONG adapter) {
    if (magic != G9_MAGIC)
        return "none (G9R1 magic absent)";
    if (adapter == G9_T6031)
        return "Apple M3 Max (G9_T6031)";
    if (adapter == G9_COMPARATOR)
        return "Glass9x reference comparator (non-HW, rejected)";
    if (adapter == 0u)
        return "inactive (AGX not started)";
    return "unrecognized (rejected)";
}

typedef const char *(*pfn_g9_renderer)(void);
typedef unsigned (*pfn_g9_timing)(void);
typedef int (*pfn_g9_begin)(unsigned, unsigned);
typedef int (*pfn_g9_clear)(unsigned);
typedef int (*pfn_g9_triangle)(const G9Vertex *);
typedef int (*pfn_g9_read)(unsigned, unsigned, unsigned *);
typedef int (*pfn_g9_present)(void *, int, int);
typedef void (*pfn_g9_end)(void);

static int run_render_self_test(void) {
    static const G9Vertex left[3] = {
        { -4.0f, -4.0f, 0.0f, 0xffe73b4bu },
        { 64.0f,  0.0f, 0.0f, 0xffe73b4bu },
        {  0.0f, 64.0f, 0.0f, 0xffe73b4bu }
    };
    static const G9Vertex right[3] = {
        {  0.0f, 64.0f, 0.0f, 0xff162b47u },
        { 64.0f, 64.0f, 0.0f, 0xff162b47u },
        { 64.0f,  0.0f, 0.0f, 0xff162b47u }
    };
    HMODULE mod;
    pfn_g9_renderer fn_renderer;
    pfn_g9_timing fn_timing;
    pfn_g9_begin fn_begin;
    pfn_g9_clear fn_clear;
    pfn_g9_triangle fn_tri;
    pfn_g9_read fn_read;
    pfn_g9_present fn_present;
    pfn_g9_end fn_end;
    const char *dll_rend;
    unsigned px_a = 0u, px_b = 0u, px_c = 0u, px_oob = 0u;
    char line[200];
    int ok = 0;

    mod = load_sibling_dll("GXPGPU.DLL");
    if (!mod) {
        wsprintfA(line, "RENDER_TEST=FAIL (LoadLibrary GXPGPU.DLL failed err=0x%08lX)\r\n",
                  (unsigned long)GetLastError());
        out_str(line);
        return 0;
    }

    fn_renderer = (pfn_g9_renderer)(void *)GetProcAddress(mod, "g9_renderer");
    fn_timing   = (pfn_g9_timing)(void *)GetProcAddress(mod, "g9_timing");
    fn_begin    = (pfn_g9_begin)(void *)GetProcAddress(mod, "g9_begin");
    fn_clear    = (pfn_g9_clear)(void *)GetProcAddress(mod, "g9_clear");
    fn_tri      = (pfn_g9_triangle)(void *)GetProcAddress(mod, "g9_triangle");
    fn_read     = (pfn_g9_read)(void *)GetProcAddress(mod, "g9_read");
    fn_present  = (pfn_g9_present)(void *)GetProcAddress(mod, "g9_present");
    fn_end      = (pfn_g9_end)(void *)GetProcAddress(mod, "g9_end");

    if (!fn_renderer || !fn_timing || !fn_begin || !fn_clear ||
        !fn_tri || !fn_read || !fn_present || !fn_end) {
        out_str("RENDER_TEST=FAIL (GXPGPU.DLL export missing)\r\n");
        FreeLibrary(mod);
        return 0;
    }

    dll_rend = fn_renderer();
    wsprintfA(line, "DLL_RENDERER=%s\r\nDLL_TIMING=0x%08lX\r\n",
              dll_rend ? dll_rend : "NULL", (unsigned long)fn_timing());
    out_str(line);

    if (!str_eq(dll_rend, "Apple M3 Max")) {
        out_str("RENDER_TEST=FAIL (DLL_RENDERER mismatch)\r\n");
        FreeLibrary(mod);
        return 0;
    }

    if (fn_begin(1281u, 800u)) {
        out_str("RENDER_TEST=FAIL (accepted oversized 1281x800 surface)\r\n");
        fn_end();
        FreeLibrary(mod);
        return 0;
    }
    if (!fn_begin(64u, 64u)) {
        out_str("RENDER_TEST=FAIL (g9_begin 64x64 failed)\r\n");
        FreeLibrary(mod);
        return 0;
    }

    /* Confirm g9_renderer() succeeds while session holds single GPU owner handle. */
    if (!str_eq(fn_renderer(), "Apple M3 Max")) {
        out_str("RENDER_TEST=FAIL (active-session g9_renderer mismatch)\r\n");
        fn_end();
        FreeLibrary(mod);
        return 0;
    }

    if (!fn_clear(0xff0e1632u)) {
        out_str("RENDER_STAGE=g9_clear\r\n");
    } else if (fn_read(64u, 0u, &px_oob)) {
        out_str("RENDER_STAGE=oob_read_accepted\r\n");
    } else if (!fn_tri(left)) {
        out_str("RENDER_STAGE=g9_triangle_left\r\n");
    } else if (!fn_read(2u, 2u, &px_a) || px_a != 0xffe73b4bu ||
               !fn_read(63u, 63u, &px_b) || px_b != 0xff0e1632u ||
               !fn_read(31u, 32u, &px_c) || px_c != 0xff0e1632u) {
        wsprintfA(line, "RENDER_STAGE=read_left (a=0x%08lX b=0x%08lX c=0x%08lX)\r\n",
                  (unsigned long)px_a, (unsigned long)px_b, (unsigned long)px_c);
        out_str(line);
    } else if (!fn_tri(right)) {
        out_str("RENDER_STAGE=g9_triangle_right\r\n");
    } else if (!fn_read(31u, 32u, &px_c) || px_c != 0xff162b47u) {
        wsprintfA(line, "RENDER_STAGE=read_right (c=0x%08lX)\r\n", (unsigned long)px_c);
        out_str(line);
    } else {
        BITMAPINFO info;
        HDC dc = CreateCompatibleDC(NULL);
        void *bits = NULL;
        HBITMAP dib = NULL;
        HGDIOBJ old = NULL;
        zero_bytes(&info, (unsigned)sizeof(info));
        info.bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = 64;
        info.bmiHeader.biHeight = -64;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        if (!dc) {
            out_str("RENDER_STAGE=CreateCompatibleDC\r\n");
        } else {
            dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0u);
            if (!dib || !bits) {
                out_str("RENDER_STAGE=CreateDIBSection\r\n");
            } else {
                old = SelectObject(dc, dib);
                if (!old) {
                    out_str("RENDER_STAGE=SelectObject\r\n");
                } else if (!fn_present(dc, 0, 0)) {
                    out_str("RENDER_STAGE=g9_present\r\n");
                } else {
                    const DWORD *dib_px = (const DWORD *)bits;
                    DWORD d_a, d_c, d_b;
                    unsigned post_c = 0u;
                    GdiFlush();
                    d_a = dib_px[2u * 64u + 2u] & 0x00ffffffu;
                    d_c = dib_px[32u * 64u + 31u] & 0x00ffffffu;
                    d_b = dib_px[63u * 64u + 63u] & 0x00ffffffu;
                    if (d_a == 0x00e73b4bu && d_c == 0x00162b47u && d_b == 0x00162b47u &&
                        fn_read(31u, 32u, &post_c) && post_c == 0xff162b47u) {
                        ok = 1;
                    } else {
                        wsprintfA(line,
                                  "RENDER_STAGE=dib_verify (a=0x%06lX c=0x%06lX b=0x%06lX post=0x%08lX)\r\n",
                                  (unsigned long)d_a, (unsigned long)d_c,
                                  (unsigned long)d_b, (unsigned long)post_c);
                        out_str(line);
                    }
                }
                if (old) SelectObject(dc, old);
            }
            if (dib) DeleteObject(dib);
            DeleteDC(dc);
        }
    }

    fn_end();
    FreeLibrary(mod);

    out_str(ok ? "RENDER_TEST=PASS\r\n" : "RENDER_TEST=FAIL\r\n");
    return ok;
}

void entry(void) {
    OSVERSIONINFOA ovi;
    HANDLE dev;
    GXP_INFO info;
    GXP_GPU_REQ_HDR req;
    GXP_GPU_PROBE_RESP probe;
    DWORD written = 0u;
    char line[256];
    int opt_render = 0;
    int hw_ready = 0;

    (void)g_data_anchor;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    parse_args(&opt_render);

    GXP_OS_INFO os;
    gxp_os_query(&os);
    if (!gxp_os_is_supported_client(&os)) {
        out_str("OS=UNSUPPORTED (requires Windows 2000 SP4 / XP SP3 x86 / XP Pro x64 SP2)\r\n");
        ExitProcess(1u);
    }

    zero_bytes(&ovi, (unsigned)sizeof(ovi));
    ovi.dwOSVersionInfoSize = (DWORD)sizeof(ovi);
    (void)GetVersionExA(&ovi);

    wsprintfA(line, "OS=NT %lu.%lu.%lu (%s)\r\n",
              (unsigned long)os.major,
              (unsigned long)os.minor,
              (unsigned long)os.build,
              ovi.szCSDVersion[0] ? ovi.szCSDVersion : "RTM");
    out_str(line);

    dev = CreateFileA(GXP_PATH,
                      GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL,
                      OPEN_EXISTING,
                      0u,
                      NULL);
    if (dev == INVALID_HANDLE_VALUE) {
        wsprintfA(line, "BRIDGE=UNAVAILABLE\r\nLAST_ERROR=0x%08lX\r\n",
                  (unsigned long)GetLastError());
        out_str(line);
        ExitProcess(1u);
    }
    out_str("BRIDGE=OPEN\r\n");

    zero_bytes(&info, (unsigned)sizeof(info));
    if (DeviceIoControl(dev, (DWORD)GXP_IOCTL_INFO,
                        NULL, 0u,
                        &info, (DWORD)sizeof(info),
                        &written, NULL) &&
        written >= (DWORD)sizeof(info)) {
        wsprintfA(line,
                  "BRIDGE_VERSION=%lu\r\nCHIP=0x%08lX\r\nBOARD=0x%08lX\r\n"
                  "CAPABILITIES=0x%08lX\r\nCAP_GPU=%u\r\n",
                  (unsigned long)info.version,
                  (unsigned long)info.chip,
                  (unsigned long)info.board,
                  (unsigned long)info.capabilities,
                  (info.capabilities & GXP_CAP_GPU) ? 1u : 0u);
        out_str(line);
    } else {
        wsprintfA(line, "BRIDGE_INFO=UNAVAILABLE (err=0x%08lX)\r\n",
                  (unsigned long)GetLastError());
        out_str(line);
    }

    req.version = GXP_GPU_ABI_VERSION;
    req.op = GXP_GPU_OP_PROBE;
    req.flags = 0u;
    req.reserved = 0u;
    zero_bytes(&probe, (unsigned)sizeof(probe));
    written = 0u;

    if (!DeviceIoControl(dev, (DWORD)GXP_IOCTL_GPU,
                         &req, (DWORD)sizeof(req),
                         &probe, (DWORD)sizeof(probe),
                         &written, NULL) ||
        written != (DWORD)sizeof(probe) ||
        probe.version != GXP_GPU_ABI_VERSION) {
        wsprintfA(line, "GPU_PROBE=FAIL (err=0x%08lX bytes=%lu)\r\n",
                  (unsigned long)GetLastError(), (unsigned long)written);
        out_str(line);
        CloseHandle(dev);
        ExitProcess(2u);
    }
    CloseHandle(dev);

    hw_ready = ((probe.flags & GXP_GPU_PROBE_HW_T6031) != 0u) ? 1 : 0;
    wsprintfA(line,
              "GPU_ABI=%lu\r\nG9_MAGIC=0x%08lX\r\nG9_ADAPTER=0x%08lX (%s)\r\n"
              "G9_HW_READY=%d\r\nG9_TIMING=0x%08lX (HZ=%lu PHASE=%lu)\r\n"
              "G9_MAX_SURFACE=%lux%lu\r\nG9_MAX_CHUNK_WORDS=%lu\r\n",
              (unsigned long)probe.version,
              (unsigned long)probe.magic,
              (unsigned long)probe.adapter,
              adapter_name(probe.magic, probe.adapter),
              hw_ready,
              (unsigned long)probe.timing,
              (unsigned long)(probe.timing >> 24),
              (unsigned long)(probe.timing & 0x00ffffffu),
              (unsigned long)probe.max_w,
              (unsigned long)probe.max_h,
              (unsigned long)probe.max_chunk_words);
    out_str(line);

    if (!hw_ready)
        ExitProcess(2u);

    if (opt_render && !run_render_self_test())
        ExitProcess(3u);

    ExitProcess(0u);
}
