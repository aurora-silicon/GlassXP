/* Shared declarations for GXPDRAW: original NT5 x86 pixel readback
 * conformance workload for OpenGL 1.1, DirectDraw, Direct3D 7, and
 * optional Direct3D 8/9.
 */
#ifndef GXPDRAW_H
#define GXPDRAW_H

#define WINVER 0x0500
#define _WIN32_WINNT 0x0500
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

#define GXP_SCENE_W 128
#define GXP_SCENE_H 128
#define GXP_TEX_W   16
#define GXP_TEX_H   16
#define GXP_MAX_PROBES 16

/* Canonical scene colors (R, G, B, A). Chosen well-separated in RGB space
 * so 16-bit RGB565/RGB555 quantization never aliases distinct features.
 */
#define GXP_BG_R          20u
#define GXP_BG_G          40u
#define GXP_BG_B          70u
#define GXP_BG_RGB        0x142846u

#define GXP_TRI_R         220u
#define GXP_TRI_G         48u
#define GXP_TRI_B         32u
#define GXP_TRI_RGB       0xDC3020u

#define GXP_GRAD_A_R      240u
#define GXP_GRAD_A_G      24u
#define GXP_GRAD_A_B      24u
#define GXP_GRAD_B_R      24u
#define GXP_GRAD_B_G      240u
#define GXP_GRAD_B_B      24u
#define GXP_GRAD_C_R      24u
#define GXP_GRAD_C_G      24u
#define GXP_GRAD_C_B      240u

#define GXP_ZBASE_R       24u
#define GXP_ZBASE_G       200u
#define GXP_ZBASE_B       56u
#define GXP_ZBASE_RGB     0x18C838u

#define GXP_ZFAR_R        240u
#define GXP_ZFAR_G        16u
#define GXP_ZFAR_B        240u

#define GXP_ZNEAR_R       24u
#define GXP_ZNEAR_G       184u
#define GXP_ZNEAR_B       232u
#define GXP_ZNEAR_RGB     0x18B8E8u

#define GXP_AREJ_R        240u
#define GXP_AREJ_G        240u
#define GXP_AREJ_B        240u
#define GXP_AREJ_A        64u

#define GXP_APASS_R       232u
#define GXP_APASS_G       168u
#define GXP_APASS_B       24u
#define GXP_APASS_RGB     0xE8A818u

#define GXP_BLEND_R       232u
#define GXP_BLEND_G       24u
#define GXP_BLEND_B       232u
#define GXP_BLEND_A       128u
/* Blended over ZBASE (24,200,56) with alpha=128/255: (128,112,144) */
#define GXP_BLENDED_RGB   0x807090u

#define GXP_TEX_TL_R      232u
#define GXP_TEX_TL_G      40u
#define GXP_TEX_TL_B      40u
#define GXP_TEX_TL_RGB    0xE82828u

#define GXP_TEX_TR_R      40u
#define GXP_TEX_TR_G      232u
#define GXP_TEX_TR_B      40u
#define GXP_TEX_TR_RGB    0x28E828u

#define GXP_TEX_BL_R      40u
#define GXP_TEX_BL_G      104u
#define GXP_TEX_BL_B      232u
#define GXP_TEX_BL_RGB    0x2868E8u

#define GXP_TEX_BR_R      232u
#define GXP_TEX_BR_G      232u
#define GXP_TEX_BR_B      40u
#define GXP_TEX_BR_RGB    0xE8E828u

/* DirectDraw 2D sprite colors */
#define GXP_DD_TOP_R      32u
#define GXP_DD_TOP_G      216u
#define GXP_DD_TOP_B      96u
#define GXP_DD_TOP_RGB    0x20D860u

#define GXP_DD_BOT_R      48u
#define GXP_DD_BOT_G      120u
#define GXP_DD_BOT_B      232u
#define GXP_DD_BOT_RGB    0x3078E8u

#define GXP_DD_KEY_R      255u
#define GXP_DD_KEY_G      0u
#define GXP_DD_KEY_B      255u
#define GXP_DD_KEY_RGB    0xFF00FFu

#define GXP_D3DCOLOR(r, g, b, a) \
    (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

typedef enum {
    GXP_STATUS_UNAVAILABLE = 0,
    GXP_STATUS_PASS_SOFTWARE,
    GXP_STATUS_PASS_CONVERTER_SW,
    GXP_STATUS_PASS_ACCEL,
    GXP_STATUS_FAIL_PIXELS,
    GXP_STATUS_ERROR
} GxpStatus;

typedef enum {
    GXP_ORIGIN_MISSING = 0,
    GXP_ORIGIN_APP_LOCAL,
    GXP_ORIGIN_SYSTEM,
    GXP_ORIGIN_OTHER
} GxpModuleOrigin;

typedef enum {
    GXP_CLASS_NONE = 0,
    GXP_CLASS_SOFTWARE,
    GXP_CLASS_CONVERTER,
    GXP_CLASS_HARDWARE
} GxpRendererClass;

typedef struct {
    const char *name;
    unsigned x;
    unsigned y;
    uint32_t expected_rgb;
    int is_interpolated;
} GxpProbeSpec;

typedef struct {
    const char *name;
    uint32_t expected_rgb;
    uint32_t actual_rgb;
    unsigned max_delta;
    unsigned tol;
    int passed;
} GxpProbeResult;

typedef struct {
    HMODULE handle;
    GxpModuleOrigin origin;
    DWORD bytes;
    DWORD load_err;
    char name[32];
    char sha256[65];
    int app_local_present;
} GxpModuleInfo;

typedef struct {
    const char *id;
    GxpStatus status;
    GxpRendererClass rclass;
    int available;
    int pixels_passed;
    int accelerated;
    int hal_available;

    char reason[48];
    DWORD hresult;
    DWORD win32_err;
    DWORD gl_err;
    DWORD exc_code;
    DWORD exc_addr;

    GxpModuleInfo mod;

    char vendor[96];
    char renderer[128];
    char version[64];
    char driver[96];
    char device_name[96];
    char d3d_devtype[24];
    char readback_path[32];
    char surface_mem[16];
    char pixel_format[24];
    char tex_format[48];
    char d3d_ref_dll[16];

    DWORD pfd_flags;
    DWORD hal_caps;
    DWORD hel_caps;
    DWORD d3d_dev_caps;
    DWORD d3d_texop_caps;
    DWORD tex_set_hr;
    DWORD validate_hr;
    unsigned validate_passes;
    int has_validate_diag;
    unsigned sdk_version;
    unsigned r_bits;
    unsigned g_bits;
    unsigned b_bits;
    unsigned depth_bits;

    unsigned checks_passed;
    unsigned checks_total;
    unsigned max_channel_delta;
    GxpProbeResult probes[GXP_MAX_PROBES];

    int has_canvas;
    char canvas_sha256[65];
} GxpBackendResult;

typedef struct {
    char exe_dir[MAX_PATH];
    char dll_dir[MAX_PATH];
    char sys_dir[MAX_PATH];
    char dump_prefix[MAX_PATH];
    int use_custom_dll_dir;
    int dump_ppm;
    unsigned desktop_w;
    unsigned desktop_h;
    unsigned desktop_bpp;
} GxpRunConfig;

/* Freestanding SHA-256 */
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t buf[64];
    unsigned buflen;
} GxpSha256;

void gxp_sha256_init(GxpSha256 *ctx);
void gxp_sha256_update(GxpSha256 *ctx, const void *data, size_t len);
void gxp_sha256_final(GxpSha256 *ctx, uint8_t out[32]);
void gxp_sha256_hex(const uint8_t digest[32], char hex[65]);
int gxp_sha256_file(const char *path, DWORD *out_bytes, char hex[65]);

/* Freestanding memory, string, and formatting helpers */
void *gxp_alloc(size_t bytes);
void gxp_free(void *ptr);
size_t gxp_strlen(const char *s);
int gxp_strcmp(const char *a, const char *b);
int gxp_stricmp(const char *a, const char *b);
int gxp_stristr(const char *haystack, const char *needle);
void gxp_strlcpy(char *dst, const char *src, size_t cap);
void gxp_sanitize_copy(char *dst, const char *src, size_t cap);
int gxp_looks_software_name(const char *vendor, const char *renderer);

/* Appendable text buffer */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int oom;
} GxpBuf;

void gxp_buf_init(GxpBuf *b, size_t initial_cap);
void gxp_buf_free(GxpBuf *b);
void gxp_buf_puts(GxpBuf *b, const char *s);
void gxp_buf_putc(GxpBuf *b, char c);
void gxp_buf_putu(GxpBuf *b, uint32_t v);
void gxp_buf_puthex(GxpBuf *b, uint32_t v, unsigned digits);
void gxp_buf_kv_str(GxpBuf *b, const char *k, const char *v);
void gxp_buf_kv_u(GxpBuf *b, const char *k, uint32_t v);
void gxp_buf_kv_hex(GxpBuf *b, const char *k, uint32_t v, unsigned digits);

/* SEH crash-isolation trampoline (seh.S) */
int gxp_seh_call(void (*fn)(void *), void *arg, DWORD *out_code, DWORD *out_addr);

/* Module loader with app-local converter detection */
int gxp_load_module(const GxpRunConfig *cfg, const char *dll_name, GxpModuleInfo *info);
void gxp_unload_module(GxpModuleInfo *info);

/* Helper 128x128 client window for rendering backends */
HWND gxp_create_window(const char *title, int visible);
void gxp_pump_messages(HWND hwnd);
void gxp_destroy_window(HWND hwnd);

/* Result helpers and scene evaluation */
void gxp_result_init(GxpBackendResult *r, const char *id, const char *dll_name);
void gxp_set_error(GxpBackendResult *r, const char *reason, DWORD hr, DWORD win32_err);
void gxp_set_unavailable(GxpBackendResult *r, const char *reason, DWORD hr, DWORD win32_err);
void gxp_classify_pass(GxpBackendResult *r, int is_software_impl);

void gxp_fill_texture_rgba(uint8_t *rgba_16x16);
void gxp_mask_info(uint32_t mask, unsigned *shift, unsigned *bits);
uint32_t gxp_pack_rgb_masks(uint32_t r_mask, uint32_t g_mask, uint32_t b_mask,
                            uint32_t a_mask, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
uint32_t gxp_unpack_rgb_masks(uint32_t px, uint32_t r_mask, uint32_t g_mask, uint32_t b_mask);
int gxp_decode_surface_masks(const void *src_bits, int pitch, unsigned width, unsigned height,
                             unsigned bpp, uint32_t r_mask, uint32_t g_mask, uint32_t b_mask,
                             uint32_t *dst_rgb);
void gxp_evaluate_3d(const GxpRunConfig *cfg, GxpBackendResult *r, const uint32_t *canvas_rgb,
                     int is_software_impl);
void gxp_evaluate_ddraw(const GxpRunConfig *cfg, GxpBackendResult *r, const uint32_t *canvas_rgb,
                        int is_software_impl);
void gxp_dump_ppm(const GxpRunConfig *cfg, const char *backend_id, const uint32_t *canvas_rgb);

const char *gxp_status_str(GxpStatus s);
const char *gxp_origin_str(GxpModuleOrigin o);
const char *gxp_class_str(GxpRendererClass c);

/* Backend entrypoints */
void gxp_run_opengl11(const GxpRunConfig *cfg, GxpBackendResult *res);
void gxp_run_ddraw_suite(const GxpRunConfig *cfg,
                         int run_ddraw, GxpBackendResult *res_ddraw,
                         int run_d3d7_hal, GxpBackendResult *res_d3d7_hal,
                         int run_d3d7_rgb, GxpBackendResult *res_d3d7_rgb);
void gxp_run_d3d8(const GxpRunConfig *cfg, GxpBackendResult *res);
void gxp_run_d3d9(const GxpRunConfig *cfg, GxpBackendResult *res);

#endif /* GXPDRAW_H */
