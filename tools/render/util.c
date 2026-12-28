/* Freestanding utilities, FIPS 180-4 SHA-256, SEH handler, app-local DLL
 * loader/classifier, and Win32 helper window for GXPDRAW.
 */
#include "gxpdraw.h"

/* Compiler-emitted intrinsics under -ffreestanding -nostdlib */
__attribute__((used))
void *memset(void *dst, int c, size_t n) {
    unsigned char *p = (unsigned char *)dst;
    while (n--)
        *p++ = (unsigned char)c;
    return dst;
}

__attribute__((used))
void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--)
        *d++ = *s++;
    return dst;
}

/* x86-32 SEH frame matching seh.S */
typedef struct GxpSehFrame {
    struct GxpSehFrame *prev;
    void *handler;
    DWORD saved_ebp;
    DWORD saved_esp;
    DWORD saved_ebx;
    DWORD saved_esi;
    DWORD saved_edi;
    DWORD recover_eip;
    DWORD exc_code;
    DWORD exc_addr;
} GxpSehFrame;

__attribute__((used))
int __cdecl gxp_seh_handler(EXCEPTION_RECORD *rec, void *frame_ptr,
                            CONTEXT *ctx, void *dispatcher_ctx) {
    (void)dispatcher_ctx;
    if (!rec || !frame_ptr || !ctx)
        return 1; /* ExceptionContinueSearch */
    /* Do not intercept unwinds or non-continuable exceptions. */
    if (rec->ExceptionFlags & 0x67u)
        return 1;
    GxpSehFrame *f = (GxpSehFrame *)frame_ptr;
    f->exc_code = rec->ExceptionCode;
    f->exc_addr = (DWORD)(uintptr_t)rec->ExceptionAddress;
    ctx->Eip = f->recover_eip;
    ctx->Esp = f->saved_esp;
    ctx->Ebp = f->saved_ebp;
    ctx->Ebx = f->saved_ebx;
    ctx->Esi = f->saved_esi;
    ctx->Edi = f->saved_edi;
    ctx->Eax = 1u;
    return 0; /* ExceptionContinueExecution */
}

void *gxp_alloc(size_t bytes) {
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes ? bytes : 1);
}

void gxp_free(void *ptr) {
    if (ptr)
        HeapFree(GetProcessHeap(), 0, ptr);
}

size_t gxp_strlen(const char *s) {
    size_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

int gxp_strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) {
        ++a;
        ++b;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int gxp_stricmp(const char *a, const char *b) {
    while (*a && ascii_lower(*a) == ascii_lower(*b)) {
        ++a;
        ++b;
    }
    return (unsigned char)ascii_lower(*a) - (unsigned char)ascii_lower(*b);
}

int gxp_stristr(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle)
        return 0;
    for (const char *h = haystack; *h; ++h) {
        const char *a = h;
        const char *b = needle;
        while (*a && *b && ascii_lower(*a) == ascii_lower(*b)) {
            ++a;
            ++b;
        }
        if (!*b)
            return 1;
    }
    return 0;
}

void gxp_strlcpy(char *dst, const char *src, size_t cap) {
    if (!dst || cap == 0)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < cap && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

/* Copy printable single-line ASCII so reports are clean and parseable. */
void gxp_sanitize_copy(char *dst, const char *src, size_t cap) {
    if (!dst || cap == 0)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\r' || c == '\n' || c == '\t')
            c = ' ';
        if (c >= 0x20 && c <= 0x7E)
            dst[j++] = (char)c;
    }
    while (j > 0 && dst[j - 1] == ' ')
        --j;
    dst[j] = '\0';
}

int gxp_looks_software_name(const char *vendor, const char *renderer) {
    static const char *const sw_tokens[] = {
        "gdi generic",
        "llvmpipe",
        "softpipe",
        "swrast",
        "swiftshader",
        "software",
        "reference",
        "rgb emulation",
        "direct3d rgb",
        "microsoft basic render",
        "warp",
        "lavapipe",
        "mesa offscreen"
    };
    for (size_t i = 0; i < sizeof(sw_tokens) / sizeof(sw_tokens[0]); ++i) {
        if ((renderer && gxp_stristr(renderer, sw_tokens[i])) ||
            (vendor && gxp_stristr(vendor, sw_tokens[i])))
            return 1;
    }
    return 0;
}

/* ---- FIPS 180-4 SHA-256 ---- */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (unsigned i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               (uint32_t)block[i * 4 + 3];
    }
    for (unsigned i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (unsigned i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void gxp_sha256_init(GxpSha256 *ctx) {
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

void gxp_sha256_update(GxpSha256 *ctx, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    while (len > 0) {
        unsigned take = 64u - ctx->buflen;
        if (take > len)
            take = (unsigned)len;
        memcpy(ctx->buf + ctx->buflen, p, take);
        ctx->buflen += take;
        p += take;
        len -= take;
        if (ctx->buflen == 64u) {
            sha256_transform(ctx->state, ctx->buf);
            ctx->bitlen += 512u;
            ctx->buflen = 0;
        }
    }
}

void gxp_sha256_final(GxpSha256 *ctx, uint8_t out[32]) {
    uint64_t total_bits = ctx->bitlen + ((uint64_t)ctx->buflen * 8u);
    ctx->buf[ctx->buflen++] = 0x80u;
    if (ctx->buflen > 56u) {
        while (ctx->buflen < 64u)
            ctx->buf[ctx->buflen++] = 0u;
        sha256_transform(ctx->state, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56u)
        ctx->buf[ctx->buflen++] = 0u;
    for (unsigned i = 0; i < 8; ++i)
        ctx->buf[56u + i] = (uint8_t)(total_bits >> (56u - i * 8u));
    sha256_transform(ctx->state, ctx->buf);

    for (unsigned i = 0; i < 8; ++i) {
        out[i * 4]     = (uint8_t)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(ctx->state[i]);
    }
}

void gxp_sha256_hex(const uint8_t digest[32], char hex[65]) {
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; ++i) {
        hex[i * 2]     = digits[(digest[i] >> 4) & 0xFu];
        hex[i * 2 + 1] = digits[digest[i] & 0xFu];
    }
    hex[64] = '\0';
}

int gxp_sha256_file(const char *path, DWORD *out_bytes, char hex[65]) {
    if (out_bytes)
        *out_bytes = 0;
    gxp_strlcpy(hex, "none", 65);
    if (!path || !*path)
        return 0;

    HANDLE h = CreateFileA(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return 0;

    DWORD hi = 0;
    DWORD lo = GetFileSize(h, &hi);
    if (lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) {
        CloseHandle(h);
        return 0;
    }
    if (out_bytes)
        *out_bytes = lo;

    uint8_t *chunk = (uint8_t *)gxp_alloc(16384);
    if (!chunk) {
        CloseHandle(h);
        return 0;
    }

    GxpSha256 sha;
    gxp_sha256_init(&sha);
    int ok = 1;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(h, chunk, 16384, &got, NULL)) {
            ok = 0;
            break;
        }
        if (got == 0)
            break;
        gxp_sha256_update(&sha, chunk, got);
    }
    gxp_free(chunk);
    CloseHandle(h);
    if (!ok)
        return 0;

    uint8_t digest[32];
    gxp_sha256_final(&sha, digest);
    gxp_sha256_hex(digest, hex);
    return 1;
}

/* ---- Dynamic report text buffer ---- */

void gxp_buf_init(GxpBuf *b, size_t initial_cap) {
    b->cap = initial_cap ? initial_cap : 4096;
    b->data = (char *)gxp_alloc(b->cap);
    b->len = 0;
    b->oom = (b->data == NULL);
}

void gxp_buf_free(GxpBuf *b) {
    gxp_free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static int gxp_buf_reserve(GxpBuf *b, size_t extra) {
    if (b->oom)
        return 0;
    if (b->len + extra + 1 <= b->cap)
        return 1;
    size_t ncap = b->cap * 2;
    while (ncap < b->len + extra + 1)
        ncap *= 2;
    char *nd = (char *)gxp_alloc(ncap);
    if (!nd) {
        b->oom = 1;
        return 0;
    }
    if (b->len)
        memcpy(nd, b->data, b->len);
    gxp_free(b->data);
    b->data = nd;
    b->cap = ncap;
    return 1;
}

void gxp_buf_putc(GxpBuf *b, char c) {
    if (!gxp_buf_reserve(b, 1))
        return;
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

void gxp_buf_puts(GxpBuf *b, const char *s) {
    if (!s)
        return;
    size_t n = gxp_strlen(s);
    if (!n || !gxp_buf_reserve(b, n))
        return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

void gxp_buf_putu(GxpBuf *b, uint32_t v) {
    char tmp[16];
    unsigned n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n > 0)
        gxp_buf_putc(b, tmp[--n]);
}

void gxp_buf_puthex(GxpBuf *b, uint32_t v, unsigned digits) {
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = digits; i > 0; --i) {
        unsigned shift = (i - 1u) * 4u;
        gxp_buf_putc(b, hex[(v >> shift) & 0xFu]);
    }
}

void gxp_buf_kv_str(GxpBuf *b, const char *k, const char *v) {
    gxp_buf_puts(b, k);
    gxp_buf_putc(b, '=');
    gxp_buf_puts(b, (v && *v) ? v : "none");
    gxp_buf_puts(b, "\r\n");
}

void gxp_buf_kv_u(GxpBuf *b, const char *k, uint32_t v) {
    gxp_buf_puts(b, k);
    gxp_buf_putc(b, '=');
    gxp_buf_putu(b, v);
    gxp_buf_puts(b, "\r\n");
}

void gxp_buf_kv_hex(GxpBuf *b, const char *k, uint32_t v, unsigned digits) {
    gxp_buf_puts(b, k);
    gxp_buf_puts(b, "=0x");
    gxp_buf_puthex(b, v, digits);
    gxp_buf_puts(b, "\r\n");
}

/* ---- Module loader & origin classifier ---- */

static void extract_dir(const char *full_path, char *dir_out, size_t cap) {
    gxp_strlcpy(dir_out, full_path, cap);
    size_t len = gxp_strlen(dir_out);
    while (len > 0 && dir_out[len - 1] != '\\' && dir_out[len - 1] != '/')
        --len;
    if (len > 0)
        dir_out[len - 1] = '\0';
    else
        dir_out[0] = '\0';
}

static void join_path(const char *dir, const char *leaf, char *out, size_t cap) {
    size_t dlen = gxp_strlen(dir);
    gxp_strlcpy(out, dir, cap);
    if (dlen > 0 && dlen + 1 < cap && out[dlen - 1] != '\\' && out[dlen - 1] != '/') {
        out[dlen++] = '\\';
        out[dlen] = '\0';
    }
    if (dlen < cap)
        gxp_strlcpy(out + dlen, leaf, cap - dlen);
}

int gxp_load_module(const GxpRunConfig *cfg, const char *dll_name, GxpModuleInfo *info) {
    memset(info, 0, sizeof(*info));
    gxp_strlcpy(info->name, dll_name, sizeof(info->name));
    gxp_strlcpy(info->sha256, "none", sizeof(info->sha256));
    info->origin = GXP_ORIGIN_MISSING;

    const char *local_dir = cfg->use_custom_dll_dir ? cfg->dll_dir : cfg->exe_dir;
    char candidate[MAX_PATH];
    join_path(local_dir, dll_name, candidate, sizeof(candidate));

    DWORD attrs = GetFileAttributesA(candidate);
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        info->app_local_present = 1;
        info->origin = GXP_ORIGIN_APP_LOCAL;
        gxp_sha256_file(candidate, &info->bytes, info->sha256);

        HMODULE hm = LoadLibraryExA(candidate, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!hm) {
            info->load_err = GetLastError();
            return 0;
        }
        info->handle = hm;
        return 1;
    }

    HMODULE hm = LoadLibraryA(dll_name);
    if (!hm) {
        info->load_err = GetLastError();
        info->origin = GXP_ORIGIN_MISSING;
        return 0;
    }

    info->handle = hm;
    char actual_path[MAX_PATH];
    actual_path[0] = '\0';
    if (GetModuleFileNameA(hm, actual_path, sizeof(actual_path)) > 0) {
        char actual_dir[MAX_PATH];
        extract_dir(actual_path, actual_dir, sizeof(actual_dir));
        if (gxp_stricmp(actual_dir, local_dir) == 0 ||
            gxp_stricmp(actual_dir, cfg->exe_dir) == 0)
            info->origin = GXP_ORIGIN_APP_LOCAL;
        else if (gxp_stricmp(actual_dir, cfg->sys_dir) == 0)
            info->origin = GXP_ORIGIN_SYSTEM;
        else
            info->origin = GXP_ORIGIN_OTHER;
        gxp_sha256_file(actual_path, &info->bytes, info->sha256);
    } else {
        info->origin = GXP_ORIGIN_OTHER;
    }
    return 1;
}

void gxp_unload_module(GxpModuleInfo *info) {
    if (info && info->handle) {
        FreeLibrary(info->handle);
        info->handle = NULL;
    }
}

/* ---- Helper 128x128 rendering window ---- */

static const char GXP_WND_CLASS[] = "GXPDrawConformanceWnd";
static int g_wnd_class_registered = 0;

static LRESULT CALLBACK gxp_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND)
        return 1;
    return DefWindowProcA(hwnd, msg, wp, lp);
}

HWND gxp_create_window(const char *title, int visible) {
    HINSTANCE hinst = GetModuleHandleA(NULL);
    if (!g_wnd_class_registered) {
        WNDCLASSEXA wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = gxp_wndproc;
        wc.hInstance = hinst;
        wc.lpszClassName = GXP_WND_CLASS;
        if (!RegisterClassExA(&wc))
            return NULL;
        g_wnd_class_registered = 1;
    }

    DWORD style = WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    DWORD ex_style = WS_EX_TOOLWINDOW;
    if (visible) {
        style |= WS_VISIBLE;
        ex_style |= WS_EX_TOPMOST;
    }

    HWND hwnd = CreateWindowExA(ex_style, GXP_WND_CLASS, title, style,
                                16, 16, GXP_SCENE_W, GXP_SCENE_H,
                                NULL, NULL, hinst, NULL);
    if (hwnd && visible) {
        ShowWindow(hwnd, SW_SHOWNA);
        UpdateWindow(hwnd);
        gxp_pump_messages(hwnd);
    }
    return hwnd;
}

void gxp_pump_messages(HWND hwnd) {
    MSG msg;
    for (int i = 0; i < 64 && PeekMessageA(&msg, hwnd, 0, 0, PM_REMOVE); ++i) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

void gxp_destroy_window(HWND hwnd) {
    if (hwnd) {
        DestroyWindow(hwnd);
        gxp_pump_messages(NULL);
    }
}
