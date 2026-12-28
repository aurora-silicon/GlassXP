/* Glass9x G9XGL.DLL: original app-local Win32 i486 OpenGL 1.1
 * fixed-function frontend backed dynamically by G9XGPU.DLL (../g9xgpu.h).
 *
 * Design boundaries:
 * - App-local DLL (and shared core for ../compat/OPENGL32.DLL), NOT a global
 *   system replacement on a real OS installation.
 * - Freestanding / no CRT, pure i486 + x87, PE32 subsystem 4.0 (Win95/98/Me).
 * - One context per client process (matches G9XGPU.DLL backend constraint).
 * - Max surface 640x480, opaque 0xFFRRGGBB color buffer, 16-bit depth buffer
 *   (all eight comparisons), blending (source-alpha, additive, multiply,
 *   inverse-source-color, opaque overwrite, plus dst-alpha equivalences for
 *   GL_ALPHA_BITS == 0), 1D & 2D textures up to 131072 texels, perspective UVs,
 *   nearest/linear filtering and optional mip blending, post-texture fog, lighting
 *   + color material, user clip planes, texture matrix + TexGen, evaluators,
 *   selection & feedback, display lists, pixel transfer/maps/zoom, color mask,
 *   polygon mode/offset, and color logic ops.
 * - Legacy untextured opaque non-depth draws continue to route through
 *   g9_triangle(); extended draws route through g9_triangle_ex()/g9_triangle_fx().
 * - Absent hardware planes (stencil buffer, accumulation buffer, depth readback,
 *   anti-aliased smoothing) fail closed with
 *   GL_INVALID_OPERATION where required by OpenGL 1.1 / Glass9x policy.
 */
#define _GDI32_
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0400
#endif

#include <windows.h>
#include <GL/gl.h>
#include "../g9xgpu.h"
#include "../sampling.h"
#include "g9xgl.h"
#include "arrays.h"

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

#define G9GL_MAX_W          640u
#define G9GL_MAX_H          480u
#define G9GL_MAX_TEX_SIZE   256u
#define G9GL_MAX_TEXTURES   2048u
#define G9GL_MV_STACK_MAX   32u
#define G9GL_PROJ_STACK_MAX 8u
#define G9GL_TEX_STACK_MAX  8u
#define G9GL_CLIP_MAX_VERTS 16u
#define G9GL_SCR_MAX_VERTS  20u

enum {
    G9GL_TEX_FMT_RGBA = 0,
    G9GL_TEX_FMT_RGB,
    G9GL_TEX_FMT_LUMINANCE,
    G9GL_TEX_FMT_LUMINANCE_ALPHA,
    G9GL_TEX_FMT_ALPHA,
    G9GL_TEX_FMT_INTENSITY
};

/* Display-list bytecode opcodes (interpreted in display_list.h). */
enum {
    G9DL_NOP = 0,
    G9DL_BEGIN,
    G9DL_END,
    G9DL_VERTEX4F,
    G9DL_COLOR4F,
    G9DL_NORMAL3F,
    G9DL_TEXCOORD4F,
    G9DL_EDGE_FLAG,
    G9DL_INDEXF,
    G9DL_RECTF,
    G9DL_MATRIX_MODE,
    G9DL_LOAD_IDENTITY,
    G9DL_LOAD_MATRIXF,
    G9DL_MULT_MATRIXF,
    G9DL_PUSH_MATRIX,
    G9DL_POP_MATRIX,
    G9DL_TRANSLATEF,
    G9DL_SCALEF,
    G9DL_ROTATEF,
    G9DL_ORTHO,
    G9DL_FRUSTUM,
    G9DL_ENABLE,
    G9DL_DISABLE,
    G9DL_CULL_FACE,
    G9DL_FRONT_FACE,
    G9DL_SHADE_MODEL,
    G9DL_POLYGON_MODE,
    G9DL_POLYGON_OFFSET,
    G9DL_HINT,
    G9DL_VIEWPORT,
    G9DL_DEPTH_RANGE,
    G9DL_SCISSOR,
    G9DL_CLEAR_COLOR,
    G9DL_CLEAR_DEPTH,
    G9DL_CLEAR_INDEX,
    G9DL_CLEAR_STENCIL,
    G9DL_CLEAR_ACCUM,
    G9DL_CLEAR,
    G9DL_DEPTH_FUNC,
    G9DL_DEPTH_MASK,
    G9DL_COLOR_MASK,
    G9DL_INDEX_MASK,
    G9DL_STENCIL_FUNC,
    G9DL_STENCIL_MASK,
    G9DL_STENCIL_OP,
    G9DL_ACCUM,
    G9DL_BLEND_FUNC,
    G9DL_ALPHA_FUNC,
    G9DL_LOGIC_OP,
    G9DL_DRAW_BUFFER,
    G9DL_READ_BUFFER,
    G9DL_LINE_WIDTH,
    G9DL_POINT_SIZE,
    G9DL_LINE_STIPPLE,
    G9DL_POLY_STIPPLE,
    G9DL_BIND_TEXTURE,
    G9DL_TEX_PARAMI,
    G9DL_TEX_PARAMF,
    G9DL_TEX_PARAMFV,
    G9DL_TEX_ENVI,
    G9DL_TEX_ENVFV,
    G9DL_TEX_GENI,
    G9DL_TEX_GENFV,
    G9DL_PRIORITIZE_TEX,
    G9DL_TEX_IMAGE_1D,
    G9DL_TEX_IMAGE_2D,
    G9DL_TEX_SUB_1D,
    G9DL_TEX_SUB_2D,
    G9DL_COPY_TEX_IMAGE_1D,
    G9DL_COPY_TEX_IMAGE_2D,
    G9DL_COPY_TEX_SUB_1D,
    G9DL_COPY_TEX_SUB_2D,
    G9DL_LIGHTF,
    G9DL_LIGHTFV,
    G9DL_MATERIALF,
    G9DL_MATERIALFV,
    G9DL_LIGHT_MODELF,
    G9DL_LIGHT_MODELFV,
    G9DL_COLOR_MATERIAL,
    G9DL_FOGF,
    G9DL_FOGFV,
    G9DL_CLIP_PLANE,
    G9DL_RASTER_POS4F,
    G9DL_BITMAP,
    G9DL_DRAW_PIXELS,
    G9DL_COPY_PIXELS,
    G9DL_PIXEL_ZOOM,
    G9DL_PIXEL_TRANSFERF,
    G9DL_PIXEL_MAP,
    G9DL_PUSH_ATTRIB,
    G9DL_POP_ATTRIB,
    G9DL_LIST_BASE,
    G9DL_CALL_LIST,
    G9DL_CALL_LISTS,
    G9DL_INIT_NAMES,
    G9DL_PUSH_NAME,
    G9DL_POP_NAME,
    G9DL_LOAD_NAME,
    G9DL_PASS_THROUGH,
    G9DL_MAP1,
    G9DL_MAP2,
    G9DL_MAP_GRID1F,
    G9DL_MAP_GRID2F,
    G9DL_EVAL_COORD1F,
    G9DL_EVAL_COORD2F,
    G9DL_EVAL_POINT1,
    G9DL_EVAL_POINT2,
    G9DL_EVAL_MESH1,
    G9DL_EVAL_MESH2
};

/* Non-const initialized global guarantees a non-zero PE32 BaseOfData,
 * required by the Windows 95/98/Me loader. */
static volatile DWORD g_data_anchor = 0x39474C31u;

typedef struct {
    int swap_bytes;
    int lsb_first;
    GLint row_length;
    GLint skip_rows;
    GLint skip_pixels;
    GLint alignment;
} G9GlPixelStore;

typedef struct {
    int enabled;
    GLenum mode;
    float obj_plane[4];
    float eye_plane[4];
} G9TexGenCoord;

typedef struct {
    float x, y, z, w;
    float ex, ey, ez, ew;
    float r, g, b, a;
    float u, v;
    float fog;
    int edge_flag;
} ClipVert;

typedef struct {
    float x, y, z;
    float r, g, b, a;
    float u, v, invw;
    float fog;
} ScreenVert;

/* Rectangular atlases can be up to 1024 pixels on one axis. */
#define G9GL_LEVELS 11
typedef struct {
    unsigned width, height;
    int internal_mode;
    GLint internal_format;
    unsigned *argb;
} G9GlLevel;

typedef struct {
    int used, instantiated;
    GLenum target_bound;
    GLuint name;
    unsigned gen;
    G9GlLevel image[G9GL_LEVELS];
    GLenum wrap_s;
    GLenum wrap_t;
    GLenum min_filter;
    GLenum mag_filter;
    float priority;
    float border_color[4];
} G9GlTexObj;

#define G9GL_CLIENT_DEPTH 16u
typedef struct {
    GLbitfield mask;
    G9GlClientArrayState arrays;
    G9GlPixelStore pack, unpack;
} G9ClientSlot;

typedef struct {
    unsigned client_depth;
    G9ClientSlot client_stack[G9GL_CLIENT_DEPTH];
    int allocated;
    int offscreen;
    int double_buffer;
    DWORD owner_thread;
    HDC hdc;

    unsigned fb_width;
    unsigned fb_height;

    /* Viewport (OpenGL bottom-left origin) & depth range */
    GLint vp_x, vp_y;
    GLsizei vp_w, vp_h;
    float depth_near, depth_far;

    /* Scissor (OpenGL bottom-left origin) */
    int scissor_enabled;
    GLint sc_x, sc_y;
    GLsizei sc_w, sc_h;

    /* Clear & current vertex attributes */
    float clear_rgba[4];
    unsigned clear_argb;
    float clear_depth;
    float clear_index;
    float accum_clear[4];
    float cur_color[4];
    float cur_texcoord[4];
    float cur_normal[3];
    float cur_index;
    int cur_edge_flag;

    /* Client vertex array state (OpenGL 1.1 Section 2.8) */
    G9GlClientArrayState arrays;

    /* Depth & stencil state */
    int depth_test_enabled;
    int depth_mask;
    GLenum depth_func;

    GLint stencil_clear;
    GLint stencil_ref;
    GLuint stencil_value_mask;
    GLuint stencil_write_mask;
    GLenum stencil_func;
    GLenum stencil_fail;
    GLenum stencil_zfail;
    GLenum stencil_zpass;

    /* Color/alpha/blend/logic/dither/buffer state */
    int color_mask[4];
    GLuint index_mask;
    GLenum draw_buffer;
    GLenum read_buffer;
    int dither_enabled;
    int color_logic_op;
    int index_logic_op;
    GLenum logic_op_mode;

    int alpha_test;
    GLenum alpha_func;
    GLfloat alpha_ref;
    int blend_enabled;
    GLenum blend_src;
    GLenum blend_dst;

    /* 1D & 2D texture state & object table (slot 0 is default 2D texture 0;
     * tex1d_zero is default 1D texture 0) */
    int tex1d_enabled;
    int tex2d_enabled;
    GLenum tex_env_mode;
    float tex_env_color[4];
    unsigned bound_tex_slot;
    unsigned bound_tex1d_slot;
    GLuint next_tex_name;
    G9GlTexObj tex1d_zero;
    G9GlTexObj textures[G9GL_MAX_TEXTURES];
    G9GlLevel proxy_1d[G9GL_LEVELS];
    G9GlLevel proxy_2d[G9GL_LEVELS];
    int gpu_tex_valid;
    int gpu_tex_is_chain;
    int gpu_tex_is_1d;
    GLuint gpu_tex_name;
    unsigned gpu_tex_gen, gpu_tex_level;

    /* TexGen (S, T, R, Q) */
    G9TexGenCoord texgen[4];
    int texgen_any;

    /* User clip planes (GL_CLIP_PLANE0..5 stored in eye coordinates) */
    double clip_planes[6][4];
    unsigned clip_plane_mask;

    /* Culling, polygon mode/offset, shading, hints */
    int cull_enabled;
    GLenum cull_mode;
    GLenum front_face;
    GLenum shade_model;
    GLenum poly_mode_front;
    GLenum poly_mode_back;
    float poly_offset_factor;
    float poly_offset_units;
    int poly_offset_fill;
    int poly_offset_line;
    int poly_offset_point;
    GLfloat line_width, point_size;
    GLenum hints[5];

    /* Pixel pack & unpack store */
    G9GlPixelStore pack;
    G9GlPixelStore unpack;

    /* Matrix stacks (column-major 4x4) */
    GLenum matrix_mode;
    float mv_stack[G9GL_MV_STACK_MAX][16];
    unsigned mv_top;
    float proj_stack[G9GL_PROJ_STACK_MAX][16];
    unsigned proj_top;
    float tex_stack[G9GL_TEX_STACK_MAX][16];
    unsigned tex_top;
    int tex_mat_identity;
    float mvp[16];
    int mvp_dirty;

    /* Immediate-mode primitive assembly */
    int in_begin;
    int capture_vertices;
    G9Geometry geometry;
    GLenum prim_mode;
    unsigned prim_count;
    unsigned strip_parity;
    ClipVert v_first;
    ClipVert v_buf[4];

    /* Latched OpenGL error */
    GLenum error;
} G9GlContext;

/* Forward declarations for sibling modules included at bottom of g9xgl.c. */
static void game_reset(void);
static int game_get(GLenum, GLfloat *);
static int game_enable(GLenum, int);
static int game_is_enabled(GLenum, int *);
static int game_floor_i(float);
static int game_ceil_i(float);
static int game_fixed16(float);
static int game_edge(int, int, int, int, int, int);
static int game_exclusive(int, int, int, int);
static void game_line_stipple_reset(void);
static int game_submit_stippled_triangle(G9GlContext *, const ScreenVert *,
    const ScreenVert *, const ScreenVert *, float, float, float, float, unsigned, unsigned);

static void light_reset(void);
static int light_get(GLenum, GLfloat *);
static int light_enable(GLenum, int);
static inline int light_is_enabled(GLenum, GLboolean *);
static void light_vertex(G9GlContext *, ClipVert *, const float *, const float *);
static void light_color_material_sync(const float *);
static int light_fog_active(void);
static unsigned light_fog_color_argb(void);
static void light_eval_raster_color(float, float, float, float, float *);

static void px_store_init(G9GlPixelStore *);
static int px_store_is_default(const G9GlPixelStore *);
static void px_reset(void);
static int px_transfer_is_identity(void);
static int px_validate_format_type(G9GlContext *, GLenum, GLenum, int, unsigned *, unsigned *);
static unsigned px_row_stride_bytes(const G9GlPixelStore *, unsigned, unsigned, unsigned);
static void px_unpack_rect_argb(unsigned *, unsigned, unsigned, unsigned, unsigned, unsigned,
                                int, GLenum, GLenum, const G9GlPixelStore *, const void *);
static void px_pack_pixel(unsigned char *, unsigned, unsigned, GLenum, GLenum,
                          const G9GlPixelStore *, int);
static void px_tex_image_common(G9GlContext *, int, int, GLint, GLint, GLsizei, GLsizei,
                                GLint, GLenum, GLenum, const GLvoid *);
static int px_get(const G9GlContext *, GLenum, GLfloat *);

static void sf_reset(void);
static int sf_active(void);
static void sf_reset_line_flag(void);
static const void *sf_get_select_ptr(void);
static const void *sf_get_feedback_ptr(void);
static void sf_submit_point(const G9GlContext *, const ScreenVert *);
static void sf_submit_line(const G9GlContext *, const ScreenVert *, const ScreenVert *);
static void sf_submit_polygon(const G9GlContext *, const ScreenVert *, unsigned);
static void sf_submit_raster(float, float, float, float, float, const float *, const float *);
static int sf_get(GLenum, GLfloat *);

static void eval_reset(void);
static int eval_enable(GLenum, int);
static int eval_is_enabled(GLenum, GLboolean *);
static int eval_get(GLenum, GLfloat *);

static void dlist_reset(void);
static void dlist_free_all(void);
static int dlist_compiling(void);
static int dlist_exec_also(void);
static int dlist_pause(int);
static GLuint g_dl_get_list_base(void);
static void g_dl_set_list_base(GLuint);
static int dlist_get(GLenum, GLfloat *);
static void dlist_rec_op0(unsigned);
static void dlist_rec_u1(unsigned, GLuint);
static void dlist_rec_u2(unsigned, GLuint, GLuint);
static void dlist_rec_u3(unsigned, GLuint, GLuint, GLuint);
static void dlist_rec_u4(unsigned, GLuint, GLuint, GLuint, GLuint);
static void dlist_rec_i1(unsigned, GLint);
static void dlist_rec_i2(unsigned, GLint, GLint);
static void dlist_rec_i4(unsigned, GLint, GLint, GLint, GLint);
static void dlist_rec_f1(unsigned, float);
static void dlist_rec_f2(unsigned, float, float);
static void dlist_rec_f3(unsigned, float, float, float);
static void dlist_rec_f4(unsigned, float, float, float, float);
static void dlist_rec_f6(unsigned, float, float, float, float, float, float);
static void dlist_rec_u1f1(unsigned, GLuint, float);
static void dlist_rec_u1f2(unsigned, GLuint, float, float);
static void dlist_rec_u1f4(unsigned, GLuint, const float *);
static void dlist_rec_u2f1(unsigned, GLuint, GLuint, float);
static void dlist_rec_u2f4(unsigned, GLuint, GLuint, const float *);
static void dlist_rec_mat16(unsigned, const float *);
static void dlist_rec_clip_plane(GLenum, const double *);
static void dlist_rec_poly_stipple(const G9GlContext *, const GLubyte *);
static void dlist_rec_pixel_map(GLenum, GLsizei, const float *);
static void dlist_rec_prioritize(GLsizei, const GLuint *, const GLclampf *);
static void dlist_rec_copy_tex(unsigned, GLenum, GLint, GLint, GLint, GLint,
                               GLint, GLint, GLsizei, GLsizei, GLint);
static void dlist_rec_tex_image(int, GLint, GLint, GLsizei, GLsizei, GLint,
                                GLenum, GLenum, const GLvoid *);
static void dlist_rec_tex_subimage(int, GLint, GLint, GLint, GLsizei, GLsizei,
                                   GLenum, GLenum, const GLvoid *);
static void dlist_rec_bitmap(const G9GlContext *, GLsizei, GLsizei, GLfloat,
                             GLfloat, GLfloat, GLfloat, const GLubyte *);
static void dlist_rec_draw_pixels(const G9GlContext *, GLsizei, GLsizei,
                                  GLenum, GLenum, const GLvoid *);
static void dlist_rec_copy_pixels(GLint, GLint, GLsizei, GLsizei, GLenum);
static void dlist_rec_map1(GLenum, float, float, GLint, GLint, const void *, int);
static void dlist_rec_map2(GLenum, float, float, GLint, GLint, float, float,
                           GLint, GLint, const void *, int);
static void dlist_rec_map_grid2(GLint, float, float, GLint, float, float);
static void dlist_rec_eval_mesh1(GLenum, GLint, GLint);
static void dlist_rec_eval_mesh2(GLenum, GLint, GLint, GLint, GLint);

static void submit_point(G9GlContext *, const ClipVert *);
static void submit_point_ex(G9GlContext *, const ClipVert *, float);
static void submit_line(G9GlContext *, const ClipVert *, const ClipVert *);
static void submit_line_ex(G9GlContext *, const ClipVert *, const ClipVert *, float);
static GLenum drawable_buffer(const G9GlContext *);
static int parse_tex_internal_format(GLint, int *);

static G9GlContext g_ctx;
static G9GlContext *g_current;

/* Track last pixel format applied via wglSetPixelFormat (single-context scope).
 * g_in_gdi_pf_query prevents GDI32 <-> OPENGL32 recursion on Win9x when
 * g9xgl.c is linked into an app-local OPENGL32.DLL. */
static HDC g_pf_hdc;
static int g_pf_index;
static int g_pf_double_buffer;
static int g_in_gdi_pf_query;

/* ---- Freestanding memory & math helpers (no CRT, no libm, pure i486) ---- */

static void zero_bytes(void *ptr, unsigned n) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    unsigned i;
    for (i = 0u; i < n; i++)
        p[i] = 0u;
}

static void copy_mat(float *dst, const float *src) {
    unsigned i;
    for (i = 0u; i < 16u; i++)
        dst[i] = src[i];
}

static void identity_mat(float *m) {
    unsigned i;
    for (i = 0u; i < 16u; i++)
        m[i] = 0.0f;
    m[0] = 1.0f;
    m[5] = 1.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
}

static int mat_is_identity(const float *m) {
    unsigned i;
    for (i = 0u; i < 16u; i++) {
        float want = (i == 0u || i == 5u || i == 10u || i == 15u) ? 1.0f : 0.0f;
        if (m[i] != want)
            return 0;
    }
    return 1;
}

/* Column-major 4x4 multiply: out = a * b (out may alias a or b). */
static void mul_mat(float *out, const float *a, const float *b) {
    float tmp[16];
    unsigned c, r, k;
    for (c = 0u; c < 4u; c++) {
        for (r = 0u; r < 4u; r++) {
            float sum = 0.0f;
            for (k = 0u; k < 4u; k++)
                sum += a[k * 4u + r] * b[c * 4u + k];
            tmp[c * 4u + r] = sum;
        }
    }
    copy_mat(out, tmp);
}

/* Invert column-major 4x4 matrix in double precision (Gauss-Jordan with
 * partial pivoting). Returns 1 on success, 0 if singular. */
static int invert_mat4_double(double inv_out[16], const float m[16]) {
    double a[4][8];
    unsigned r, c, col, piv;

    for (r = 0u; r < 4u; r++) {
        for (c = 0u; c < 4u; c++) {
            a[r][c] = (double)m[c * 4u + r];
            a[r][c + 4u] = (r == c) ? 1.0 : 0.0;
        }
    }

    for (col = 0u; col < 4u; col++) {
        double best = 0.0;
        piv = col;
        for (r = col; r < 4u; r++) {
            double v = a[r][col];
            if (v < 0.0) v = -v;
            if (v > best) {
                best = v;
                piv = r;
            }
        }
        if (!(best > 1.0e-300))
            return 0;
        if (piv != col) {
            for (c = 0u; c < 8u; c++) {
                double t = a[col][c];
                a[col][c] = a[piv][c];
                a[piv][c] = t;
            }
        }
        {
            double inv_p = 1.0 / a[col][col];
            for (c = col; c < 8u; c++)
                a[col][c] *= inv_p;
        }
        for (r = 0u; r < 4u; r++) {
            if (r != col && a[r][col] != 0.0) {
                double f = a[r][col];
                for (c = col; c < 8u; c++)
                    a[r][c] -= f * a[col][c];
            }
        }
    }

    for (r = 0u; r < 4u; r++)
        for (c = 0u; c < 4u; c++)
            inv_out[c * 4u + r] = a[r][c + 4u];
    return 1;
}

static float clamp01f(float v) {
    if (!(v > 0.0f)) return 0.0f;
    if (v >= 1.0f) return 1.0f;
    return v;
}

static int is_finite_f(float v) {
    return (v >= -1.0e30f) && (v <= 1.0e30f);
}

static unsigned float_to_u8(float v) {
    if (!(v > 0.0f)) return 0u;
    if (v >= 1.0f) return 255u;
    return (unsigned)(int)(v * 255.0f + 0.5f);
}

static unsigned pack_argb(float r, float g, float b) {
    unsigned ur = float_to_u8(r);
    unsigned ug = float_to_u8(g);
    unsigned ub = float_to_u8(b);
    return 0xFF000000u | (ur << 16) | (ug << 8) | ub;
}

static unsigned pack_argba(float r, float g, float b, float a) {
    unsigned ua = float_to_u8(a);
    unsigned ur = float_to_u8(r);
    unsigned ug = float_to_u8(g);
    unsigned ub = float_to_u8(b);
    return (ua << 24) | (ur << 16) | (ug << 8) | ub;
}

/* Pure C IEEE-754 single-precision sqrt via Newton-Raphson (no libm). */
static float g9_sqrtf(float x) {
    union { float f; unsigned u; } cvt;
    float y;
    unsigned i;
    if (!(x > 0.0f))
        return 0.0f;
    cvt.f = x;
    cvt.u = (cvt.u >> 1) + 0x1FC00000u;
    y = cvt.f;
    for (i = 0u; i < 5u; i++)
        y = 0.5f * (y + x / y);
    return y;
}

/* Exact quadrant-reduced degree sin/cos using double-precision Taylor series
 * on [-45, +45] degrees (max error < 1e-10; exact on 90-degree multiples). */
static void g9_sincos_deg(double deg, float *out_sin, float *out_cos) {
    static const double PI_OVER_180 = 0.01745329251994329577;
    double turns, rem, r, r2, s, c;
    int q;

    if (!(deg >= -1.0e12 && deg <= 1.0e12)) {
        *out_sin = 0.0f;
        *out_cos = 1.0f;
        return;
    }

    turns = deg / 360.0;
    if (turns >= 0.0)
        q = (int)(turns + 0.5);
    else
        q = (int)(turns - 0.5);
    rem = deg - (double)q * 360.0;

    q = 0;
    while (rem > 45.0) {
        rem -= 90.0;
        q = (q + 1) & 3;
    }
    while (rem < -45.0) {
        rem += 90.0;
        q = (q + 3) & 3;
    }

    r = rem * PI_OVER_180;
    r2 = r * r;
    s = r * (1.0 - r2 * ((1.0 / 6.0) - r2 * ((1.0 / 120.0) -
        r2 * ((1.0 / 5040.0) - r2 * ((1.0 / 362880.0) - r2 * (1.0 / 39916800.0))))));
    c = 1.0 - r2 * (0.5 - r2 * ((1.0 / 24.0) -
        r2 * ((1.0 / 720.0) - r2 * ((1.0 / 40320.0) - r2 * (1.0 / 3628800.0)))));

    switch (q) {
    case 0:
        *out_sin = (float)s;
        *out_cos = (float)c;
        break;
    case 1:
        *out_sin = (float)c;
        *out_cos = (float)(-s);
        break;
    case 2:
        *out_sin = (float)(-s);
        *out_cos = (float)(-c);
        break;
    default:
        *out_sin = (float)(-c);
        *out_cos = (float)s;
        break;
    }
}

/* ---- Context & error helpers ---- */

static G9GlContext *active_ctx(void) {
    if (!g_current || !g_current->allocated)
        return NULL;
    if (g_current->owner_thread != GetCurrentThreadId())
        return NULL;
    return g_current;
}

static void set_error(G9GlContext *ctx, GLenum err) {
    if (ctx && ctx->error == GL_NO_ERROR)
        ctx->error = err;
}

static float *current_matrix(G9GlContext *ctx) {
    if (ctx->matrix_mode == GL_PROJECTION)
        return ctx->proj_stack[ctx->proj_top];
    if (ctx->matrix_mode == GL_TEXTURE)
        return ctx->tex_stack[ctx->tex_top];
    return ctx->mv_stack[ctx->mv_top];
}

static void mark_matrix_dirty(G9GlContext *ctx) {
    if (ctx->matrix_mode == GL_TEXTURE)
        ctx->tex_mat_identity = mat_is_identity(ctx->tex_stack[ctx->tex_top]);
    else
        ctx->mvp_dirty = 1;
}

static void update_mvp(G9GlContext *ctx) {
    if (ctx->mvp_dirty) {
        mul_mat(ctx->mvp,
                ctx->proj_stack[ctx->proj_top],
                ctx->mv_stack[ctx->mv_top]);
        ctx->mvp_dirty = 0;
    }
}

static void init_tex_obj(G9GlTexObj *tex, GLuint name) {
    zero_bytes(tex, (unsigned)sizeof(*tex));
    tex->used = 1;
    tex->name = name;
    tex->image[0].internal_mode = G9GL_TEX_FMT_RGBA;
    tex->wrap_s = GL_REPEAT;
    tex->wrap_t = GL_REPEAT;
    tex->min_filter = GL_NEAREST;
    tex->mag_filter = GL_NEAREST;
    tex->priority = 1.0f;
}

static void free_level(G9GlLevel *image) {
    if (image->argb) GlobalFree((HGLOBAL)image->argb);
    zero_bytes(image, (unsigned)sizeof(*image));
}

static void free_tex_pixels(G9GlTexObj *tex) {
    for (unsigned l = 0u; l < G9GL_LEVELS; ++l)
        free_level(&tex->image[l]);
}

static void free_all_textures(G9GlContext *ctx) {
    unsigned i;
    if (!ctx)
        return;
    free_tex_pixels(&ctx->tex1d_zero);
    ctx->tex1d_zero.used = 0;
    for (i = 0u; i < G9GL_MAX_TEXTURES; i++) {
        free_tex_pixels(&ctx->textures[i]);
        ctx->textures[i].used = 0;
        ctx->textures[i].name = 0u;
    }
    ctx->bound_tex_slot = 0u;
    ctx->bound_tex1d_slot = 0u;
    ctx->gpu_tex_valid = 0;
}

static int find_tex_slot(const G9GlContext *ctx, GLuint name) {
    unsigned i;
    if (name == 0u)
        return 0;
    for (i = 1u; i < G9GL_MAX_TEXTURES; i++) {
        if (ctx->textures[i].used && ctx->textures[i].name == name)
            return (int)i;
    }
    return -1;
}

static int alloc_tex_slot(G9GlContext *ctx, GLuint name) {
    unsigned i;
    for (i = 1u; i < G9GL_MAX_TEXTURES; i++) {
        if (!ctx->textures[i].used) {
            init_tex_obj(&ctx->textures[i], name);
            return (int)i;
        }
    }
    return -1;
}

static G9GlTexObj *bound_tex(G9GlContext *ctx) {
    return &ctx->textures[ctx->bound_tex_slot];
}

static G9GlTexObj *bound_tex_1d(G9GlContext *ctx) {
    return (ctx->bound_tex1d_slot == 0u) ? &ctx->tex1d_zero
                                         : &ctx->textures[ctx->bound_tex1d_slot];
}

static int active_tex_is_1d(const G9GlContext *ctx) {
    return (!ctx->tex2d_enabled && ctx->tex1d_enabled) ? 1 : 0;
}

static const G9GlTexObj *active_tex_obj(const G9GlContext *ctx) {
    if (ctx->tex2d_enabled)
        return &ctx->textures[ctx->bound_tex_slot];
    if (ctx->tex1d_enabled)
        return (ctx->bound_tex1d_slot == 0u) ? &ctx->tex1d_zero
                                             : &ctx->textures[ctx->bound_tex1d_slot];
    return &ctx->textures[ctx->bound_tex_slot];
}

static void init_context_state(G9GlContext *ctx, unsigned w, unsigned h,
                               HDC hdc, int offscreen, int dbl) {
    unsigned i;
    zero_bytes(ctx, (unsigned)sizeof(*ctx));
    ctx->allocated = 1;
    ctx->offscreen = offscreen;
    ctx->double_buffer = dbl;
    ctx->owner_thread = GetCurrentThreadId();
    ctx->hdc = hdc;
    ctx->fb_width = w;
    ctx->fb_height = h;

    ctx->vp_x = 0;
    ctx->vp_y = 0;
    ctx->vp_w = (GLsizei)w;
    ctx->vp_h = (GLsizei)h;
    ctx->depth_near = 0.0f;
    ctx->depth_far = 1.0f;

    ctx->scissor_enabled = 0;
    ctx->sc_x = 0;
    ctx->sc_y = 0;
    ctx->sc_w = (GLsizei)w;
    ctx->sc_h = (GLsizei)h;

    ctx->clear_rgba[0] = 0.0f;
    ctx->clear_rgba[1] = 0.0f;
    ctx->clear_rgba[2] = 0.0f;
    ctx->clear_rgba[3] = 0.0f;
    ctx->clear_argb = 0xFF000000u;
    ctx->clear_depth = 1.0f;
    ctx->clear_index = 0.0f;

    ctx->cur_color[0] = 1.0f;
    ctx->cur_color[1] = 1.0f;
    ctx->cur_color[2] = 1.0f;
    ctx->cur_color[3] = 1.0f;
    ctx->cur_texcoord[0] = 0.0f;
    ctx->cur_texcoord[1] = 0.0f;
    ctx->cur_texcoord[2] = 0.0f;
    ctx->cur_texcoord[3] = 1.0f;
    ctx->cur_normal[0] = 0.0f;
    ctx->cur_normal[1] = 0.0f;
    ctx->cur_normal[2] = 1.0f;
    ctx->cur_index = 1.0f;
    ctx->cur_edge_flag = 1;

    g9gl_arrays_init(&ctx->arrays);
    px_store_init(&ctx->pack);
    px_store_init(&ctx->unpack);
    px_reset();
    sf_reset();
    eval_reset();
    dlist_reset();
    game_reset();
    light_reset();

    ctx->depth_test_enabled = 0;
    ctx->depth_mask = 1;
    ctx->depth_func = GL_LESS;

    ctx->stencil_clear = 0;
    ctx->stencil_ref = 0;
    ctx->stencil_value_mask = 0xFFFFFFFFu;
    ctx->stencil_write_mask = 0xFFFFFFFFu;
    ctx->stencil_func = GL_ALWAYS;
    ctx->stencil_fail = GL_KEEP;
    ctx->stencil_zfail = GL_KEEP;
    ctx->stencil_zpass = GL_KEEP;

    ctx->color_mask[0] = 1;
    ctx->color_mask[1] = 1;
    ctx->color_mask[2] = 1;
    ctx->color_mask[3] = 1;
    ctx->index_mask = 0xFFFFFFFFu;
    ctx->draw_buffer = dbl ? GL_BACK : GL_FRONT;
    ctx->read_buffer = dbl ? GL_BACK : GL_FRONT;
    ctx->dither_enabled = 1;
    ctx->color_logic_op = 0;
    ctx->index_logic_op = 0;
    ctx->logic_op_mode = GL_COPY;

    ctx->alpha_func = GL_ALWAYS;
    ctx->blend_enabled = 0;
    ctx->blend_src = GL_ONE;
    ctx->blend_dst = GL_ZERO;

    ctx->tex1d_enabled = 0;
    ctx->tex2d_enabled = 0;
    ctx->tex_env_mode = GL_MODULATE;
    ctx->bound_tex_slot = 0u;
    ctx->bound_tex1d_slot = 0u;
    ctx->next_tex_name = 1u;
    init_tex_obj(&ctx->textures[0], 0u);
    ctx->textures[0].target_bound = GL_TEXTURE_2D;
    init_tex_obj(&ctx->tex1d_zero, 0u);
    ctx->tex1d_zero.target_bound = GL_TEXTURE_1D;
    ctx->gpu_tex_valid = 0;

    for (i = 0u; i < 4u; i++) {
        ctx->texgen[i].enabled = 0;
        ctx->texgen[i].mode = GL_EYE_LINEAR;
    }
    ctx->texgen[0].obj_plane[0] = 1.0f;
    ctx->texgen[0].eye_plane[0] = 1.0f;
    ctx->texgen[1].obj_plane[1] = 1.0f;
    ctx->texgen[1].eye_plane[1] = 1.0f;

    ctx->cull_enabled = 0;
    ctx->cull_mode = GL_BACK;
    ctx->front_face = GL_CCW;
    ctx->shade_model = GL_SMOOTH;
    ctx->poly_mode_front = GL_FILL;
    ctx->poly_mode_back = GL_FILL;
    ctx->line_width = ctx->point_size = 1.0f;
    for (i = 0u; i < 5u; i++)
        ctx->hints[i] = GL_DONT_CARE;

    ctx->matrix_mode = GL_MODELVIEW;
    identity_mat(ctx->mv_stack[0]);
    ctx->mv_top = 0u;
    identity_mat(ctx->proj_stack[0]);
    ctx->proj_top = 0u;
    identity_mat(ctx->tex_stack[0]);
    ctx->tex_top = 0u;
    ctx->tex_mat_identity = 1;
    identity_mat(ctx->mvp);
    ctx->mvp_dirty = 0;

    ctx->in_begin = 0;
    ctx->error = GL_NO_ERROR;
}

static int query_hdc_size(HDC hdc, unsigned *out_w, unsigned *out_h) {
    HWND hwnd;
    RECT rc;
    HGDIOBJ hbmp;
    BITMAP bm;
    int w = 0, h = 0;

    if (!hdc)
        return 0;

    hwnd = WindowFromDC(hdc);
    if (hwnd != NULL) {
        if (GetClientRect(hwnd, &rc)) {
            w = (int)(rc.right - rc.left);
            h = (int)(rc.bottom - rc.top);
        }
    } else {
        hbmp = GetCurrentObject(hdc, OBJ_BITMAP);
        if (hbmp != NULL) {
            zero_bytes(&bm, (unsigned)sizeof(bm));
            if (GetObjectA(hbmp, (int)sizeof(bm), &bm) >= (int)sizeof(bm) &&
                bm.bmWidth > 0 && bm.bmHeight > 0) {
                w = (int)bm.bmWidth;
                h = (int)bm.bmHeight;
            }
        }
        if (w <= 1 && h <= 1) {
            if (GetClipBox(hdc, &rc) != ERROR && rc.right > rc.left && rc.bottom > rc.top) {
                w = (int)(rc.right - rc.left);
                h = (int)(rc.bottom - rc.top);
            }
        }
    }

    if (w <= 0 || h <= 0 || (unsigned)w > G9GL_MAX_W || (unsigned)h > G9GL_MAX_H)
        return 0;

    *out_w = (unsigned)w;
    *out_h = (unsigned)h;
    return 1;
}

/* ---- Color write mask & color logic op helpers ---- */

static int color_write_rgb_mask(const G9GlContext *ctx) {
    if (ctx->draw_buffer == GL_NONE)
        return 0;
    return (ctx->color_mask[0] ? 1 : 0) |
           (ctx->color_mask[1] ? 2 : 0) |
           (ctx->color_mask[2] ? 4 : 0);
}

static int active_logic_op(const G9GlContext *ctx) {
    return ctx->color_logic_op ? (int)ctx->logic_op_mode : -1;
}

static unsigned apply_logic_op_argb(unsigned src, unsigned dst, GLenum op) {
    unsigned s = src & 0x00FFFFFFu;
    unsigned d = dst & 0x00FFFFFFu;
    unsigned r;
    switch (op) {
    case GL_CLEAR:         r = 0u; break;
    case GL_SET:           r = 0x00FFFFFFu; break;
    case GL_COPY:          r = s; break;
    case GL_COPY_INVERTED: r = ~s; break;
    case GL_NOOP:          r = d; break;
    case GL_INVERT:        r = ~d; break;
    case GL_AND:           r = s & d; break;
    case GL_NAND:          r = ~(s & d); break;
    case GL_OR:            r = s | d; break;
    case GL_NOR:           r = ~(s | d); break;
    case GL_XOR:           r = s ^ d; break;
    case GL_EQUIV:         r = ~(s ^ d); break;
    case GL_AND_REVERSE:   r = s & (~d); break;
    case GL_AND_INVERTED:  r = (~s) & d; break;
    case GL_OR_REVERSE:    r = s | (~d); break;
    case GL_OR_INVERTED:   r = (~s) | d; break;
    default:               r = s; break;
    }
    return 0xFF000000u | (r & 0x00FFFFFFu);
}

static unsigned merge_rgb_mask(unsigned new_px, unsigned old_px, int rgb_mask) {
    unsigned keep = 0u;
    if (rgb_mask & 1) keep |= 0x00FF0000u;
    if (rgb_mask & 2) keep |= 0x0000FF00u;
    if (rgb_mask & 4) keep |= 0x000000FFu;
    return 0xFF000000u | (new_px & keep) | (old_px & ~keep);
}

static int snapshot_rect(G9GlContext *ctx, unsigned **out_buf,
                         int x0, int y0, int w, int h) {
    unsigned *buf;
    int y, x;
    if (w <= 0 || h <= 0)
        return 0;
    buf = (unsigned *)GlobalAlloc(GMEM_FIXED, (SIZE_T)((unsigned)w * (unsigned)h * sizeof(unsigned)));
    if (!buf) {
        set_error(ctx, GL_OUT_OF_MEMORY);
        return 0;
    }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            unsigned px = 0xFF000000u;
            (void)g9_read((unsigned)(x0 + x), (unsigned)(y0 + y), &px);
            buf[(unsigned)y * (unsigned)w + (unsigned)x] = px;
        }
    }
    *out_buf = buf;
    return 1;
}

static int compute_clip_box_g9(const G9GlContext *ctx,
                               float *cx0, float *cy0, float *cx1, float *cy1);

static int snapshot_clip_box(G9GlContext *ctx, unsigned **out_buf,
                             int *sx0, int *sy0, int *sw, int *sh) {
    float fx0, fy0, fx1, fy1;
    int x0, y0, x1, y1;
    if (!compute_clip_box_g9(ctx, &fx0, &fy0, &fx1, &fy1))
        return 0;
    x0 = (int)fx0;
    y0 = (int)fy0;
    x1 = (int)fx1;
    y1 = (int)fy1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)ctx->fb_width) x1 = (int)ctx->fb_width;
    if (y1 > (int)ctx->fb_height) y1 = (int)ctx->fb_height;
    if (x0 >= x1 || y0 >= y1)
        return 0;
    *sx0 = x0; *sy0 = y0; *sw = x1 - x0; *sh = y1 - y0;
    return snapshot_rect(ctx, out_buf, x0, y0, x1 - x0, y1 - y0);
}

static void apply_masked_or_logic_restore(G9GlContext *ctx, unsigned *snap,
                                          int sx0, int sy0, int sw, int sh,
                                          int rgb_mask, int lop) {
    int y, x;
    int min_x = sw, min_y = sh, max_x = -1, max_y = -1;
    ctx->gpu_tex_valid = 0;
    for (y = 0; y < sh; y++) {
        for (x = 0; x < sw; x++) {
            unsigned idx = (unsigned)y * (unsigned)sw + (unsigned)x;
            unsigned old_px = snap[idx];
            unsigned new_px = 0xFF000000u;
            unsigned out_px;
            (void)g9_read((unsigned)(sx0 + x), (unsigned)(sy0 + y), &new_px);
            if (lop >= 0 && lop != (int)GL_COPY && lop != (int)GL_NOOP) {
                if ((new_px & 0x00FFFFFFu) != (old_px & 0x00FFFFFFu))
                    out_px = apply_logic_op_argb(new_px, old_px, (GLenum)lop);
                else
                    out_px = old_px;
            } else {
                out_px = new_px;
            }
            out_px = merge_rgb_mask(out_px, old_px, rgb_mask) | 0xFF000000u;
            snap[idx] = out_px;
            if ((out_px & 0x00FFFFFFu) != (new_px & 0x00FFFFFFu)) {
                if (x < min_x) min_x = x;
                if (x > max_x) max_x = x;
                if (y < min_y) min_y = y;
                if (y > max_y) max_y = y;
            }
        }
    }
    if (min_x <= max_x && min_y <= max_y) {
        int ty, tx;
        for (ty = min_y; ty <= max_y; ty += (int)G9_TILE) {
            int th = (max_y - ty + 1 < (int)G9_TILE) ? (max_y - ty + 1) : (int)G9_TILE;
            for (tx = min_x; tx <= max_x; tx += (int)G9_TILE) {
                int tw = (max_x - tx + 1 < (int)G9_TILE) ? (max_x - tx + 1) : (int)G9_TILE;
                (void)g9_blit((unsigned)(sx0 + tx), (unsigned)(sy0 + ty),
                              (unsigned)tw, (unsigned)th, 0u,
                              snap + (unsigned)ty * (unsigned)sw + (unsigned)tx,
                              (unsigned)sw);
            }
        }
    }
    GlobalFree((HGLOBAL)snap);
}

/* ---- User clip planes, TexGen & texture matrix ---- */

static float clip_user_dist(const G9GlContext *ctx, const ClipVert *v, unsigned plane) {
    const double *eq = ctx->clip_planes[plane];
    return (float)(eq[0] * (double)v->ex + eq[1] * (double)v->ey +
                   eq[2] * (double)v->ez + eq[3] * (double)v->ew);
}

static int clip_eye_point_ok(float xe, float ye, float ze, float we) {
    const G9GlContext *ctx = active_ctx();
    unsigned i;
    if (!ctx || ctx->clip_plane_mask == 0u)
        return 1;
    for (i = 0u; i < 6u; i++) {
        if ((ctx->clip_plane_mask & (1u << i)) != 0u) {
            const double *eq = ctx->clip_planes[i];
            double d = eq[0] * (double)xe + eq[1] * (double)ye +
                       eq[2] * (double)ze + eq[3] * (double)we;
            if (!(d >= 0.0))
                return 0;
        }
    }
    return 1;
}

static void compute_vertex_texcoord(const G9GlContext *ctx,
                                    const float obj[4], const float eye[4],
                                    float out[4]) {
    unsigned i;
    out[0] = ctx->cur_texcoord[0];
    out[1] = ctx->cur_texcoord[1];
    out[2] = ctx->cur_texcoord[2];
    out[3] = ctx->cur_texcoord[3];

    if (ctx->texgen_any) {
        int sphere_done = 0;
        float sp_s = 0.0f, sp_t = 0.0f;
        for (i = 0u; i < 4u; i++) {
            const G9TexGenCoord *tg = &ctx->texgen[i];
            if (!tg->enabled)
                continue;
            if (tg->mode == GL_OBJECT_LINEAR) {
                out[i] = tg->obj_plane[0] * obj[0] + tg->obj_plane[1] * obj[1] +
                         tg->obj_plane[2] * obj[2] + tg->obj_plane[3] * obj[3];
            } else if (tg->mode == GL_EYE_LINEAR) {
                out[i] = tg->eye_plane[0] * eye[0] + tg->eye_plane[1] * eye[1] +
                         tg->eye_plane[2] * eye[2] + tg->eye_plane[3] * eye[3];
            } else if (tg->mode == GL_SPHERE_MAP && i < 2u) {
                if (!sphere_done) {
                    const float *m = ctx->mv_stack[ctx->mv_top];
                    double invm[16];
                    float nx, ny, nz, nlen;
                    float ux, uy, uz, ulen, ndotu, rx, ry, rz, denom;
                    if (invert_mat4_double(invm, m)) {
                        /* Normal transformed by (M^-1)^T. */
                        nx = (float)(invm[0] * ctx->cur_normal[0] + invm[1] * ctx->cur_normal[1] + invm[2] * ctx->cur_normal[2]);
                        ny = (float)(invm[4] * ctx->cur_normal[0] + invm[5] * ctx->cur_normal[1] + invm[6] * ctx->cur_normal[2]);
                        nz = (float)(invm[8] * ctx->cur_normal[0] + invm[9] * ctx->cur_normal[1] + invm[10] * ctx->cur_normal[2]);
                    } else {
                        nx = ctx->cur_normal[0]; ny = ctx->cur_normal[1]; nz = ctx->cur_normal[2];
                    }
                    nlen = g9_sqrtf(nx * nx + ny * ny + nz * nz);
                    if (nlen > 1.0e-30f) { nx /= nlen; ny /= nlen; nz /= nlen; }
                    ux = eye[0]; uy = eye[1]; uz = eye[2];
                    if (eye[3] != 1.0f && (eye[3] > 1.0e-30f || eye[3] < -1.0e-30f)) {
                        ux /= eye[3]; uy /= eye[3]; uz /= eye[3];
                    }
                    ulen = g9_sqrtf(ux * ux + uy * uy + uz * uz);
                    if (ulen > 1.0e-30f) { ux /= ulen; uy /= ulen; uz /= ulen; }
                    ndotu = nx * ux + ny * uy + nz * uz;
                    rx = ux - 2.0f * ndotu * nx;
                    ry = uy - 2.0f * ndotu * ny;
                    rz = uz - 2.0f * ndotu * nz;
                    denom = 2.0f * g9_sqrtf(rx * rx + ry * ry + (rz + 1.0f) * (rz + 1.0f));
                    if (denom > 1.0e-30f) {
                        sp_s = rx / denom + 0.5f;
                        sp_t = ry / denom + 0.5f;
                    } else {
                        sp_s = 0.5f;
                        sp_t = 0.5f;
                    }
                    sphere_done = 1;
                }
                out[i] = (i == 0u) ? sp_s : sp_t;
            }
        }
    }

    if (!ctx->tex_mat_identity) {
        const float *tm = ctx->tex_stack[ctx->tex_top];
        float s = out[0], t = out[1], r = out[2], q = out[3];
        out[0] = tm[0] * s + tm[4] * t + tm[8]  * r + tm[12] * q;
        out[1] = tm[1] * s + tm[5] * t + tm[9]  * r + tm[13] * q;
        out[2] = tm[2] * s + tm[6] * t + tm[10] * r + tm[14] * q;
        out[3] = tm[3] * s + tm[7] * t + tm[11] * r + tm[15] * q;
    }
}

/* ---- Homogeneous 6-plane clipping & 2D screen/scissor clipping ---- */

static float clip_plane_dist(const ClipVert *v, unsigned plane) {
    switch (plane) {
    case 0u: return v->w + v->z; /* near:   z >= -w (clip first to eliminate w <= 0) */
    case 1u: return v->w - v->z; /* far:    z <=  w */
    case 2u: return v->w + v->x; /* left:   x >= -w */
    case 3u: return v->w - v->x; /* right:  x <=  w */
    case 4u: return v->w + v->y; /* bottom: y >= -w */
    default: return v->w - v->y; /* top:    y <=  w */
    }
}

static unsigned clip_outcode(const ClipVert *v) {
    unsigned code = 0u;
    if (v->w + v->x < 0.0f) code |= 1u;
    if (v->w - v->x < 0.0f) code |= 2u;
    if (v->w + v->y < 0.0f) code |= 4u;
    if (v->w - v->y < 0.0f) code |= 8u;
    if (v->w + v->z < 0.0f) code |= 16u;
    if (v->w - v->z < 0.0f) code |= 32u;
    return code;
}

static ClipVert lerp_clip_vert(const ClipVert *a, const ClipVert *b, float t) {
    ClipVert o;
    o.x = a->x + (b->x - a->x) * t;
    o.y = a->y + (b->y - a->y) * t;
    o.z = a->z + (b->z - a->z) * t;
    o.w = a->w + (b->w - a->w) * t;
    o.ex = a->ex + (b->ex - a->ex) * t;
    o.ey = a->ey + (b->ey - a->ey) * t;
    o.ez = a->ez + (b->ez - a->ez) * t;
    o.ew = a->ew + (b->ew - a->ew) * t;
    o.r = a->r + (b->r - a->r) * t;
    o.g = a->g + (b->g - a->g) * t;
    o.b = a->b + (b->b - a->b) * t;
    o.a = a->a + (b->a - a->a) * t;
    o.u = a->u + (b->u - a->u) * t;
    o.v = a->v + (b->v - a->v) * t;
    o.fog = a->fog + (b->fog - a->fog) * t;
    o.edge_flag = a->edge_flag;
    return o;
}

static unsigned clip_poly_user_plane(const G9GlContext *ctx,
                                     const ClipVert *in, unsigned in_count,
                                     ClipVert *out, unsigned plane) {
    unsigned out_count = 0u, i;
    if (in_count < 3u)
        return 0u;
    for (i = 0u; i < in_count; i++) {
        const ClipVert *a = &in[i];
        const ClipVert *b = &in[(i + 1u < in_count) ? (i + 1u) : 0u];
        float da = clip_user_dist(ctx, a, plane);
        float db = clip_user_dist(ctx, b, plane);
        int in_a = (da >= 0.0f);
        int in_b = (db >= 0.0f);

        if (in_a && in_b) {
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = *b;
        } else if (in_a && !in_b) {
            float denom = da - db;
            float t = (denom > 0.0f) ? clamp01f(da / denom) : 0.0f;
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = lerp_clip_vert(a, b, t);
        } else if (!in_a && in_b) {
            float denom = db - da;
            float t = (denom > 0.0f) ? clamp01f(db / denom) : 0.0f;
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = lerp_clip_vert(b, a, t);
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = *b;
        }
    }
    return out_count;
}

static unsigned clip_poly_plane(const ClipVert *in, unsigned in_count,
                                ClipVert *out, unsigned plane) {
    unsigned out_count = 0u;
    unsigned i;
    if (in_count < 3u)
        return 0u;
    for (i = 0u; i < in_count; i++) {
        const ClipVert *a = &in[i];
        const ClipVert *b = &in[(i + 1u < in_count) ? (i + 1u) : 0u];
        float da = clip_plane_dist(a, plane);
        float db = clip_plane_dist(b, plane);
        int in_a = (da >= 0.0f);
        int in_b = (db >= 0.0f);

        if (in_a && in_b) {
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = *b;
        } else if (in_a && !in_b) {
            float denom = da - db;
            float t = (denom > 0.0f) ? clamp01f(da / denom) : 0.0f;
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = lerp_clip_vert(a, b, t);
        } else if (!in_a && in_b) {
            float denom = db - da;
            float t = (denom > 0.0f) ? clamp01f(db / denom) : 0.0f;
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = lerp_clip_vert(b, a, t);
            if (out_count < G9GL_CLIP_MAX_VERTS)
                out[out_count++] = *b;
        }
    }
    return out_count;
}

static float screen_edge_dist(const ScreenVert *v, unsigned edge,
                              float cx0, float cx1, float cy0, float cy1) {
    switch (edge) {
    case 0u: return v->x - cx0;
    case 1u: return cx1 - v->x;
    case 2u: return v->y - cy0;
    default: return cy1 - v->y;
    }
}

static ScreenVert lerp_screen_vert(const ScreenVert *a, const ScreenVert *b, float t) {
    ScreenVert o;
    float t_uv = t;
    o.x = a->x + (b->x - a->x) * t;
    o.y = a->y + (b->y - a->y) * t;
    o.z = a->z + (b->z - a->z) * t;
    o.r = a->r + (b->r - a->r) * t;
    o.g = a->g + (b->g - a->g) * t;
    o.b = a->b + (b->b - a->b) * t;
    o.a = a->a + (b->a - a->a) * t;
    o.fog = a->fog + (b->fog - a->fog) * t;
    o.invw = a->invw + (b->invw - a->invw) * t;
    if (o.invw > 0.0f) t_uv = (t * b->invw) / o.invw;
    o.u = a->u + (b->u - a->u) * t_uv;
    o.v = a->v + (b->v - a->v) * t_uv;
    return o;
}

static unsigned clip_screen_edge(const ScreenVert *in, unsigned in_count,
                                 ScreenVert *out, unsigned edge,
                                 float cx0, float cx1, float cy0, float cy1) {
    unsigned out_count = 0u;
    unsigned i;
    if (in_count < 3u)
        return 0u;
    for (i = 0u; i < in_count; i++) {
        const ScreenVert *a = &in[i];
        const ScreenVert *b = &in[(i + 1u < in_count) ? (i + 1u) : 0u];
        float da = screen_edge_dist(a, edge, cx0, cx1, cy0, cy1);
        float db = screen_edge_dist(b, edge, cx0, cx1, cy0, cy1);
        int in_a = (da >= 0.0f);
        int in_b = (db >= 0.0f);

        if (in_a && in_b) {
            if (out_count < G9GL_SCR_MAX_VERTS)
                out[out_count++] = *b;
        } else if (in_a && !in_b) {
            float denom = da - db;
            float t = (denom > 0.0f) ? clamp01f(da / denom) : 0.0f;
            if (out_count < G9GL_SCR_MAX_VERTS)
                out[out_count++] = lerp_screen_vert(a, b, t);
        } else if (!in_a && in_b) {
            float denom = db - da;
            float t = (denom > 0.0f) ? clamp01f(db / denom) : 0.0f;
            if (out_count < G9GL_SCR_MAX_VERTS)
                out[out_count++] = lerp_screen_vert(b, a, t);
            if (out_count < G9GL_SCR_MAX_VERTS)
                out[out_count++] = *b;
        }
    }
    return out_count;
}

static int compute_clip_box_g9(const G9GlContext *ctx,
                               float *cx0, float *cy0, float *cx1, float *cy1) {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = (float)ctx->fb_width;
    float y1 = (float)ctx->fb_height;

    if (ctx->scissor_enabled) {
        float sx0 = (float)ctx->sc_x;
        float sx1 = ((float)ctx->sc_x + (float)ctx->sc_w);
        float sy0 = (float)ctx->fb_height - ((float)ctx->sc_y + (float)ctx->sc_h);
        float sy1 = (float)ctx->fb_height - (float)ctx->sc_y;
        if (sx0 > x0) x0 = sx0;
        if (sy0 > y0) y0 = sy0;
        if (sx1 < x1) x1 = sx1;
        if (sy1 < y1) y1 = sy1;
    }

    if (!(x0 < x1 && y0 < y1))
        return 0;

    *cx0 = x0;
    *cy0 = y0;
    *cx1 = x1;
    *cy1 = y1;
    return 1;
}

/* Exact integer-shift UV normalizer for G9_REPEAT (and outside-interval clamp
 * for CLAMP) keeping shifted coordinates strictly within [-32, 32] whenever
 * any valid integer shift exists. */
static void normalize_tri_uv_axis(float *c0, float *c1, float *c2, int repeat) {
    float lo = *c0, hi = *c0;
    if (*c1 < lo) lo = *c1;
    if (*c2 < lo) lo = *c2;
    if (*c1 > hi) hi = *c1;
    if (*c2 > hi) hi = *c2;
    if (lo >= -32.0f && hi <= 32.0f)
        return;
    if (repeat) {
        if ((hi - lo) <= 64.0f && lo > -1.0e7f && hi < 1.0e7f) {
            int s_min = game_ceil_i(hi - 32.0f);
            int s_max = game_floor_i(lo + 32.0f);
            if (s_min <= s_max) {
                int shift = s_min + (s_max - s_min) / 2;
                float fshift = (float)shift;
                *c0 -= fshift;
                *c1 -= fshift;
                *c2 -= fshift;
            }
        }
    } else {
        if (hi <= 0.0f) {
            *c0 = 0.0f; *c1 = 0.0f; *c2 = 0.0f;
        } else if (lo >= 1.0f) {
            *c0 = 1.0f; *c1 = 1.0f; *c2 = 1.0f;
        }
    }
}

static int sync_level(G9GlContext *ctx, const G9GlTexObj *tex,
                      unsigned level, int is_1d) {
    const G9GlLevel *image = &tex->image[level];
    if (!image->argb) return 0;
    if (ctx->gpu_tex_valid && !ctx->gpu_tex_is_chain &&
        ctx->gpu_tex_is_1d == is_1d &&
        ctx->gpu_tex_level == level &&
        ctx->gpu_tex_name == tex->name && ctx->gpu_tex_gen == tex->gen)
        return 1;
    if (!g9_texture(image->width, image->height, image->argb)) {
        ctx->gpu_tex_valid = 0;
        return 0;
    }
    ctx->gpu_tex_valid = 1;
    ctx->gpu_tex_is_chain = 0;
    ctx->gpu_tex_is_1d = is_1d;
    ctx->gpu_tex_name = tex->name;
    ctx->gpu_tex_gen = tex->gen;
    ctx->gpu_tex_level = level;
    return 1;
}

static unsigned mip_chain_count(const G9GlTexObj *tex, unsigned *out_total) {
    const G9GlLevel *base = &tex->image[0];
    unsigned w, h, total, n;
    if (!base->argb) {
        if (out_total) *out_total = 0u;
        return 0u;
    }
    w = base->width;
    h = base->height;
    total = w * h;
    n = 1u;
    while ((w > 1u || h > 1u) && n < G9GL_LEVELS) {
        w = w > 1u ? w / 2u : 1u;
        h = h > 1u ? h / 2u : 1u;
        if (!tex->image[n].argb || tex->image[n].width != w ||
            tex->image[n].height != h ||
            tex->image[n].internal_mode != base->internal_mode) {
            if (out_total) *out_total = 0u;
            return 0u;
        }
        total += w * h;
        ++n;
    }
    if (out_total) *out_total = total;
    return n;
}

static int sync_chain(G9GlContext *ctx, const G9GlTexObj *tex, int is_1d) {
    const unsigned *levels[G9GL_LEVELS];
    unsigned total = 0u, count, i;
    if (ctx->gpu_tex_valid && ctx->gpu_tex_is_chain &&
        ctx->gpu_tex_is_1d == is_1d &&
        ctx->gpu_tex_name == tex->name && ctx->gpu_tex_gen == tex->gen)
        return 1;
    count = mip_chain_count(tex, &total);
    if (count == 0u || total > G9_MAX_TEXELS)
        return 0;
    for (i = 0u; i < count; i++)
        levels[i] = tex->image[i].argb;
    if (!g9_texture_chain(tex->image[0].width, tex->image[0].height, levels, count)) {
        ctx->gpu_tex_valid = 0;
        return 0;
    }
    ctx->gpu_tex_valid = 1;
    ctx->gpu_tex_is_chain = 1;
    ctx->gpu_tex_is_1d = is_1d;
    ctx->gpu_tex_name = tex->name;
    ctx->gpu_tex_gen = tex->gen;
    ctx->gpu_tex_level = 0u;
    return 1;
}

static int uses_mip_linear(const G9GlTexObj *tex) {
    return tex->min_filter == GL_NEAREST_MIPMAP_LINEAR ||
           tex->min_filter == GL_LINEAR_MIPMAP_LINEAR;
}

static int uses_mips(const G9GlTexObj *tex) {
    return tex->min_filter == GL_NEAREST_MIPMAP_NEAREST ||
           tex->min_filter == GL_LINEAR_MIPMAP_NEAREST ||
           uses_mip_linear(tex);
}

static int complete_texture(const G9GlTexObj *tex) {
    const G9GlLevel *base = &tex->image[0];
    if (!base->argb) return 0;
    if (!uses_mips(tex)) return 1;
    return mip_chain_count(tex, NULL) > 0u;
}

static void select_tex_level_and_filter(const G9GlTexObj *tex,
                                        const G9VertexEx *tri,
                                        unsigned *out_level,
                                        unsigned *out_frac,
                                        int *out_linear,
                                        int *out_use_chain) {
    int mag_lin = (tex->mag_filter == GL_LINEAR);
    int min_lin = (tex->min_filter == GL_LINEAR ||
                   tex->min_filter == GL_LINEAR_MIPMAP_NEAREST ||
                   tex->min_filter == GL_LINEAR_MIPMAP_LINEAR);
    int mip_lin = uses_mip_linear(tex);
    unsigned max_lvl = 0u;
    if (uses_mips(tex)) {
        while (max_lvl + 1u < G9GL_LEVELS &&
               (tex->image[max_lvl].width > 1u || tex->image[max_lvl].height > 1u))
            ++max_lvl;
    }
    g9_select_filter(tri, tex->image[0].width, tex->image[0].height,
                     mag_lin, min_lin, uses_mips(tex), mip_lin, max_lvl,
                     out_level, out_frac, out_linear, out_use_chain);
}

/* OpenGL 1.1 Table 3.10 GL_REPLACE semantics on G9R1:
 * G9_REPLACE replaces all 4 ARGB channels from the texture. For GL_RGB and
 * GL_LUMINANCE (stored with A=255), alpha must come from the vertex (Af) when
 * alpha test or source-alpha blending is active. For GL_ALPHA (stored with
 * RGB=255), RGB must always come from the vertex (Cf). Modulating against the
 * stored 255 channels is bit-exact: (x * 255 + 127) / 255 == x. */
static void apply_tex_replace_semantics(const G9GlTexObj *tex,
                                        unsigned *flags,
                                        unsigned *argb,
                                        unsigned count) {
    int mode;
    unsigned i;
    if (((*flags) & (G9_TEX | G9_REPLACE)) != (G9_TEX | G9_REPLACE) || !tex)
        return;
    mode = tex->image[0].internal_mode;
    if (mode == G9GL_TEX_FMT_ALPHA) {
        *flags &= ~G9_REPLACE;
        for (i = 0u; i < count; i++)
            argb[i] |= 0xFF000000u;
    } else if ((mode == G9GL_TEX_FMT_RGB || mode == G9GL_TEX_FMT_LUMINANCE) &&
               (((*flags) & 0x800u) != 0u || ((*flags) & 0x0c000008u) == G9_BLEND)) {
        *flags &= ~G9_REPLACE;
        for (i = 0u; i < count; i++)
            argb[i] = 0x00FFFFFFu | (argb[i] & 0xFF000000u);
    }
}

/* Canonicalize blend factor under GL_ALPHA_BITS == 0 (Ad == 1.0 per GL 1.1 4.1.6). */
static GLenum canonical_blend_factor(GLenum f) {
    if (f == GL_DST_ALPHA) return GL_ONE;
    if (f == GL_ONE_MINUS_DST_ALPHA) return GL_ZERO;
    return f;
}

/* Primitive paths share alpha, depth, blending and texturing state. */
static int fragment_flags(G9GlContext *ctx, unsigned *out) {
    unsigned flags = 0u;
    if (ctx->alpha_test && ctx->alpha_func != GL_ALWAYS)
        flags |= G9_ALPHA(ctx->alpha_func - GL_NEVER, float_to_u8(ctx->alpha_ref));

    if (ctx->depth_test_enabled) {
        if (ctx->depth_func == GL_NEVER)
            return 0;
        if (ctx->depth_func != GL_ALWAYS)
            flags |= G9_ZCOMPARE(ctx->depth_func - GL_NEVER);
        if (ctx->depth_mask)
            flags |= G9_ZWRITE;
    }

    if (ctx->blend_enabled && !ctx->color_logic_op) {
        GLenum s = canonical_blend_factor(ctx->blend_src);
        GLenum d = canonical_blend_factor(ctx->blend_dst);
        if (s == GL_SRC_ALPHA && d == GL_ONE_MINUS_SRC_ALPHA) flags |= G9_BLEND;
        else if (s == GL_ONE && d == GL_ONE) flags |= G9_ADD;
        else if ((s == GL_ZERO && d == GL_SRC_COLOR) ||
                 (s == GL_DST_COLOR && d == GL_ZERO)) flags |= G9_MULTIPLY;
        else if (s == GL_ZERO && d == GL_ONE_MINUS_SRC_COLOR) flags |= G9_INV_SRC_COLOR;
    }

    if (ctx->tex2d_enabled || ctx->tex1d_enabled) {
        const G9GlTexObj *tex = active_tex_obj(ctx);
        int is_1d = active_tex_is_1d(ctx);
        if (tex && complete_texture(tex)) {
            flags |= G9_TEX;
            if (ctx->tex_env_mode == GL_REPLACE)
                flags |= G9_REPLACE;
            if (tex->wrap_s == GL_REPEAT)
                flags |= G9_REPEAT_U;
            if (!is_1d && tex->wrap_t == GL_REPEAT)
                flags |= G9_REPEAT_V;
        }
    }

    *out = flags;
    return 1;
}

static int project_vertex(const G9GlContext *ctx, const ClipVert *v, ScreenVert *out) {
    if (!(v->w > 1.0e-30f) || !is_finite_f(v->w))
        return 0;
    float inv_w = 1.0f / v->w;
    out->invw = inv_w;
    out->x = (float)ctx->vp_x + (v->x * inv_w + 1.0f) * 0.5f * (float)ctx->vp_w;
    out->y = (float)ctx->fb_height -
        ((float)ctx->vp_y + (v->y * inv_w + 1.0f) * 0.5f * (float)ctx->vp_h);
    out->z = clamp01f(ctx->depth_near + (v->z * inv_w + 1.0f) * 0.5f *
                      (ctx->depth_far - ctx->depth_near));
    out->r = v->r; out->g = v->g; out->b = v->b; out->a = v->a;
    out->u = v->u; out->v = v->v;
    out->fog = v->fog;
    return is_finite_f(out->x) && is_finite_f(out->y) && is_finite_f(out->z);
}

/* Compute OpenGL 1.1 Section 3.5.5 depth offset for a screen-space triangle. */
static float compute_poly_offset(const G9GlContext *ctx,
                                 const ScreenVert *v0, const ScreenVert *v1,
                                 const ScreenVert *v2) {
    double dx1 = (double)v1->x - (double)v0->x;
    double dy1 = (double)v1->y - (double)v0->y;
    double dz1 = (double)v1->z - (double)v0->z;
    double dx2 = (double)v2->x - (double)v0->x;
    double dy2 = (double)v2->y - (double)v0->y;
    double dz2 = (double)v2->z - (double)v0->z;
    double det = dx1 * dy2 - dx2 * dy1;
    double m = 0.0;
    if (det > 1.0e-12 || det < -1.0e-12) {
        double inv = 1.0 / det;
        double dzdx = (dz1 * dy2 - dz2 * dy1) * inv;
        double dzdy = (dx1 * dz2 - dx2 * dz1) * inv;
        if (dzdx < 0.0) dzdx = -dzdx;
        if (dzdy < 0.0) dzdy = -dzdy;
        m = (dzdx > dzdy) ? dzdx : dzdy;
    }
    return (float)((double)ctx->poly_offset_factor * m +
                   (double)ctx->poly_offset_units * (1.0 / 65535.0));
}

/* Software scan-converted exact bitwise logic op for untextured/non-depth triangles. */
static void submit_logic_op_tri(G9GlContext *ctx,
                                const ScreenVert *sv0, const ScreenVert *sv1,
                                const ScreenVert *sv2, float cx0, float cy0,
                                float cx1, float cy1, int rgb_mask, GLenum lop,
                                unsigned flat_argb) {
    const ScreenVert *sv[3] = { sv0, sv1, sv2 };
    int vx[3], vy[3], left = (int)ctx->fb_width, top = (int)ctx->fb_height;
    int right = 0, bottom = 0, area, e0, e1, e2, y, x;
    float r[3], g[3], b[3];
    unsigned k;

    for (k = 0u; k < 3u; k++) {
        float tx = sv[k]->x, ty = sv[k]->y;
        int bx, by;
        if (tx < cx0) tx = cx0;
        if (tx > cx1) tx = cx1;
        if (ty < cy0) ty = cy0;
        if (ty > cy1) ty = cy1;
        vx[k] = game_fixed16(tx);
        vy[k] = game_fixed16(ty);
        r[k] = clamp01f(sv[k]->r);
        g[k] = clamp01f(sv[k]->g);
        b[k] = clamp01f(sv[k]->b);
        bx = vx[k] / 16; by = vy[k] / 16;
        if (bx < left) left = bx;
        if (bx + 1 > right) right = bx + 1;
        if (by < top) top = by;
        if (by + 1 > bottom) bottom = by + 1;
    }
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int)ctx->fb_width) right = (int)ctx->fb_width;
    if (bottom > (int)ctx->fb_height) bottom = (int)ctx->fb_height;
    if (left >= right || top >= bottom) return;

    area = game_edge(vx[0], vy[0], vx[1], vy[1], vx[2], vy[2]);
    if (area == 0) return;
    if (area < 0) {
        int ti; float tf;
        ti = vx[0]; vx[0] = vx[1]; vx[1] = ti;
        ti = vy[0]; vy[0] = vy[1]; vy[1] = ti;
        tf = r[0]; r[0] = r[1]; r[1] = tf;
        tf = g[0]; g[0] = g[1]; g[1] = tf;
        tf = b[0]; b[0] = b[1]; b[1] = tf;
        area = -area;
    }
    e0 = game_exclusive(vx[1], vy[1], vx[2], vy[2]);
    e1 = game_exclusive(vx[2], vy[2], vx[0], vy[0]);
    e2 = game_exclusive(vx[0], vy[0], vx[1], vy[1]);
    {
        double inv_a = 1.0 / (double)area;
        int is_flat = (ctx->shade_model == GL_FLAT);
        for (y = top; y < bottom; y++) {
            int py = y * 16 + 8, px = left * 16 + 8;
            int ea = game_edge(vx[1], vy[1], vx[2], vy[2], px, py);
            int eb = game_edge(vx[2], vy[2], vx[0], vy[0], px, py);
            int da = 16 * (vy[1] - vy[2]);
            int db = 16 * (vy[2] - vy[0]);
            for (x = left; x < right; x++, ea += da, eb += db) {
                int ec = area - ea - eb;
                unsigned src_px, dst_px = 0xFF000000u, out_px;
                if (ea < e0 || eb < e1 || ec < e2) continue;
                if (is_flat) {
                    src_px = flat_argb;
                } else {
                    double w0 = (double)ea * inv_a, w1 = (double)eb * inv_a, w2 = (double)ec * inv_a;
                    src_px = pack_argb((float)(w0 * r[0] + w1 * r[1] + w2 * r[2]),
                                       (float)(w0 * g[0] + w1 * g[1] + w2 * g[2]),
                                       (float)(w0 * b[0] + w1 * b[1] + w2 * b[2]));
                }
                (void)g9_read((unsigned)x, (unsigned)y, &dst_px);
                out_px = apply_logic_op_argb(src_px, dst_px, lop);
                out_px = merge_rgb_mask(out_px, dst_px, rgb_mask);
                (void)g9_blit((unsigned)x, (unsigned)y, 1u, 1u, out_px, NULL, 0u);
            }
        }
    }
}

static void submit_g9_tri_subdiv(G9GlContext *ctx,
                                 const ScreenVert *sv0, const ScreenVert *sv1,
                                 const ScreenVert *sv2, float cx0, float cy0,
                                 float cx1, float cy1, unsigned flags,
                                 unsigned flat_argb, int depth) {
    const ScreenVert *sv[3] = { sv0, sv1, sv2 };
    G9VertexEx tri[3];
    unsigned k;
    int is_1d = active_tex_is_1d(ctx);

    for (k = 0u; k < 3u; k++) {
        float tx = sv[k]->x, ty = sv[k]->y;
        if (tx < cx0) tx = cx0;
        if (tx > cx1) tx = cx1;
        if (ty < cy0) ty = cy0;
        if (ty > cy1) ty = cy1;
        tri[k].x = tx;
        tri[k].y = ty;
        tri[k].z = clamp01f(sv[k]->z);
        tri[k].argb = (ctx->shade_model == GL_FLAT)
                          ? flat_argb
                          : pack_argba(sv[k]->r, sv[k]->g, sv[k]->b, sv[k]->a);
        tri[k].u = sv[k]->u;
        tri[k].v = is_1d ? 0.5f : sv[k]->v;
    }

    if ((flags & G9_TEX) != 0u) {
        normalize_tri_uv_axis(&tri[0].u, &tri[1].u, &tri[2].u,
                              (flags & G9_REPEAT_U) != 0u);
        normalize_tri_uv_axis(&tri[0].v, &tri[1].v, &tri[2].v,
                              (flags & G9_REPEAT_V) != 0u);
        /* If wide repeating UVs still exceed [-32, 32], split the longest UV
         * edge (up to depth 4) so large tiled world surfaces never drop. */
        if (depth < 4 &&
            ((((tri[0].u < -32.0f || tri[0].u > 32.0f ||
                tri[1].u < -32.0f || tri[1].u > 32.0f ||
                tri[2].u < -32.0f || tri[2].u > 32.0f) && (flags & G9_REPEAT_U))) ||
             (((tri[0].v < -32.0f || tri[0].v > 32.0f ||
                tri[1].v < -32.0f || tri[1].v > 32.0f ||
                tri[2].v < -32.0f || tri[2].v > 32.0f) && (flags & G9_REPEAT_V))))) {
            float d01 = (sv0->u - sv1->u) * (sv0->u - sv1->u) + (sv0->v - sv1->v) * (sv0->v - sv1->v);
            float d12 = (sv1->u - sv2->u) * (sv1->u - sv2->u) + (sv1->v - sv2->v) * (sv1->v - sv2->v);
            float d20 = (sv2->u - sv0->u) * (sv2->u - sv0->u) + (sv2->v - sv0->v) * (sv2->v - sv0->v);
            ScreenVert mid;
            if (d01 >= d12 && d01 >= d20) {
                mid = lerp_screen_vert(sv0, sv1, 0.5f);
                submit_g9_tri_subdiv(ctx, sv0, &mid, sv2, cx0, cy0, cx1, cy1, flags, flat_argb, depth + 1);
                submit_g9_tri_subdiv(ctx, &mid, sv1, sv2, cx0, cy0, cx1, cy1, flags, flat_argb, depth + 1);
            } else if (d12 >= d20) {
                mid = lerp_screen_vert(sv1, sv2, 0.5f);
                submit_g9_tri_subdiv(ctx, sv0, sv1, &mid, cx0, cy0, cx1, cy1, flags, flat_argb, depth + 1);
                submit_g9_tri_subdiv(ctx, sv0, &mid, sv2, cx0, cy0, cx1, cy1, flags, flat_argb, depth + 1);
            } else {
                mid = lerp_screen_vert(sv2, sv0, 0.5f);
                submit_g9_tri_subdiv(ctx, sv0, sv1, &mid, cx0, cy0, cx1, cy1, flags, flat_argb, depth + 1);
                submit_g9_tri_subdiv(ctx, &mid, sv1, sv2, cx0, cy0, cx1, cy1, flags, flat_argb, depth + 1);
            }
            return;
        }
    }

    {
        const float rhw[3] = { sv0->invw, sv1->invw, sv2->invw };
        const G9GlTexObj *tex = active_tex_obj(ctx);
        unsigned draw_flags = flags;
        unsigned level = 0u, frac = 0u;
        int use_linear = 0, use_chain = 0;
        const float *fog_ptr = NULL;
        float fog_vals[3];
        unsigned fog_col = 0u;

        if ((draw_flags & G9_TEX) != 0u) {
            unsigned vcol[3] = { tri[0].argb, tri[1].argb, tri[2].argb };
            select_tex_level_and_filter(tex, tri, &level, &frac, &use_linear, &use_chain);
            if (use_chain) {
                if (!sync_chain(ctx, tex, is_1d)) {
                    set_error(ctx, GL_INVALID_OPERATION);
                    return;
                }
            } else if (!sync_level(ctx, tex, level, is_1d)) {
                set_error(ctx, GL_INVALID_OPERATION);
                return;
            }
            apply_tex_replace_semantics(tex, &draw_flags, vcol, 3u);
            tri[0].argb = vcol[0];
            tri[1].argb = vcol[1];
            tri[2].argb = vcol[2];
        }
        if ((draw_flags & G9_TEX) && light_fog_active()) {
            fog_vals[0] = clamp01f(sv0->fog);
            fog_vals[1] = clamp01f(sv1->fog);
            fog_vals[2] = clamp01f(sv2->fog);
            fog_ptr = fog_vals;
            fog_col = light_fog_color_argb();
        }
        if (use_chain) {
            if (!g9_sampled_mip(tri, draw_flags, rhw,
                                tex->image[0].width, tex->image[0].height,
                                use_linear, use_linear, fog_ptr, fog_col,
                                level, frac))
                set_error(ctx, GL_INVALID_OPERATION);
        } else {
            if (!g9_sampled(tri, draw_flags, rhw,
                            tex->image[0].width, tex->image[0].height,
                            use_linear, use_linear, fog_ptr, fog_col))
                set_error(ctx, GL_INVALID_OPERATION);
        }
    }
}

static void submit_triangle_ex(G9GlContext *ctx,
                               const ClipVert *c0,
                               const ClipVert *c1,
                               const ClipVert *c2,
                               const ClipVert *provoking,
                               int e01, int e12, int e20) {
    static ClipVert cbuf_a[G9GL_CLIP_MAX_VERTS];
    static ClipVert cbuf_b[G9GL_CLIP_MAX_VERTS];
    static ScreenVert sbuf_a[G9GL_SCR_MAX_VERTS];
    static ScreenVert sbuf_b[G9GL_SCR_MAX_VERTS];
    const ClipVert *csrc;
    const ScreenVert *ssrc;
    unsigned count, i, plane, edge;
    unsigned o0, o1, o2;
    unsigned flags = 0u;
    float cx0, cy0, cx1, cy1;
    unsigned flat_argb = 0xFF000000u;
    int need_scr_clip = 0;
    int is_front = 1;
    GLenum pmode;
    float z_off = 0.0f;

    if (ctx->vp_w <= 0 || ctx->vp_h <= 0)
        return;

    if (!is_finite_f(c0->x) || !is_finite_f(c0->y) || !is_finite_f(c0->z) || !is_finite_f(c0->w) ||
        !is_finite_f(c1->x) || !is_finite_f(c1->y) || !is_finite_f(c1->z) || !is_finite_f(c1->w) ||
        !is_finite_f(c2->x) || !is_finite_f(c2->y) || !is_finite_f(c2->z) || !is_finite_f(c2->w))
        return;

    o0 = clip_outcode(c0);
    o1 = clip_outcode(c1);
    o2 = clip_outcode(c2);
    if ((o0 & o1 & o2) != 0u)
        return;

    cbuf_a[0] = *c0; cbuf_a[0].edge_flag = e01;
    cbuf_a[1] = *c1; cbuf_a[1].edge_flag = e12;
    cbuf_a[2] = *c2; cbuf_a[2].edge_flag = e20;
    count = 3u;
    csrc = cbuf_a;

    if (ctx->clip_plane_mask != 0u) {
        ClipVert *in_p = cbuf_a;
        ClipVert *out_p = cbuf_b;
        for (plane = 0u; plane < 6u && count >= 3u; plane++) {
            if ((ctx->clip_plane_mask & (1u << plane)) != 0u) {
                ClipVert *tmp;
                count = clip_poly_user_plane(ctx, in_p, count, out_p, plane);
                tmp = in_p; in_p = out_p; out_p = tmp;
            }
        }
        if (count < 3u)
            return;
        if (in_p != cbuf_a) {
            for (i = 0u; i < count; i++) cbuf_a[i] = in_p[i];
        }
    }

    if ((o0 | o1 | o2) != 0u || ctx->clip_plane_mask != 0u ||
        !(c0->w > 0.0f && c1->w > 0.0f && c2->w > 0.0f)) {
        ClipVert *in_p = cbuf_a;
        ClipVert *out_p = cbuf_b;
        for (plane = 0u; plane < 6u && count >= 3u; plane++) {
            ClipVert *tmp;
            count = clip_poly_plane(in_p, count, out_p, plane);
            tmp = in_p; in_p = out_p; out_p = tmp;
        }
        if (count < 3u)
            return;
        csrc = in_p;
    }

    for (i = 0u; i < count; i++) {
        ScreenVert *v = &sbuf_a[i];
        if (!project_vertex(ctx, &csrc[i], v))
            return;
    }

    /* Compute signed polygon area across ALL clipped vertices (prevents false
     * culling when a clipped polygon's first 3 vertices are nearly collinear). */
    {
        float area_gl = 0.0f;
        for (i = 1u; i + 1u < count; i++) {
            float dx1 = sbuf_a[i].x - sbuf_a[0].x;
            float dy1 = sbuf_a[i].y - sbuf_a[0].y;
            float dx2 = sbuf_a[i + 1u].x - sbuf_a[0].x;
            float dy2 = sbuf_a[i + 1u].y - sbuf_a[0].y;
            area_gl += -(dx1 * dy2 - dy1 * dx2);
        }
        if (ctx->cull_enabled) {
            if (ctx->cull_mode == GL_FRONT_AND_BACK || area_gl == 0.0f)
                return;
            is_front = (ctx->front_face == GL_CCW) ? (area_gl > 0.0f) : (area_gl < 0.0f);
            if ((ctx->cull_mode == GL_FRONT && is_front) ||
                (ctx->cull_mode == GL_BACK && !is_front))
                return;
        } else {
            is_front = (ctx->front_face == GL_CCW) ? (area_gl >= 0.0f) : (area_gl <= 0.0f);
        }
    }

    pmode = is_front ? ctx->poly_mode_front : ctx->poly_mode_back;

    /* Handle GL_LINE and GL_POINT polygon modes (OpenGL 1.1 Section 3.5.4). */
    if (pmode == GL_LINE || pmode == GL_POINT) {
        if ((pmode == GL_LINE && ctx->poly_offset_line) ||
            (pmode == GL_POINT && ctx->poly_offset_point))
            z_off = compute_poly_offset(ctx, &sbuf_a[0], &sbuf_a[1], &sbuf_a[2]);
        if (pmode == GL_LINE) {
            if (e01) submit_line_ex(ctx, c0, c1, z_off);
            if (e12) submit_line_ex(ctx, c1, c2, z_off);
            if (e20) submit_line_ex(ctx, c2, c0, z_off);
        } else {
            if (e01) submit_point_ex(ctx, c0, z_off);
            if (e12) submit_point_ex(ctx, c1, z_off);
            if (e20) submit_point_ex(ctx, c2, z_off);
        }
        return;
    }

    if (ctx->poly_offset_fill) {
        z_off = compute_poly_offset(ctx, &sbuf_a[0], &sbuf_a[1], &sbuf_a[2]);
        if (z_off != 0.0f) {
            for (i = 0u; i < count; i++)
                sbuf_a[i].z = clamp01f(sbuf_a[i].z + z_off);
        }
    }

    if (sf_active()) {
        sf_submit_polygon(ctx, sbuf_a, count);
        return;
    }

    if (!compute_clip_box_g9(ctx, &cx0, &cy0, &cx1, &cy1))
        return;
    if (!fragment_flags(ctx, &flags))
        return;

    if ((flags & G9_TEX) != 0u) {
        if (!is_finite_f(c0->u) || !is_finite_f(c0->v) ||
            !is_finite_f(c1->u) || !is_finite_f(c1->v) ||
            !is_finite_f(c2->u) || !is_finite_f(c2->v))
            return;
    }

    for (i = 0u; i < count; i++) {
        if (sbuf_a[i].x < cx0 || sbuf_a[i].x > cx1 ||
            sbuf_a[i].y < cy0 || sbuf_a[i].y > cy1)
            need_scr_clip = 1;
    }

    ssrc = sbuf_a;
    if (need_scr_clip) {
        ScreenVert *in_s = sbuf_a;
        ScreenVert *out_s = sbuf_b;
        for (edge = 0u; edge < 4u && count >= 3u; edge++) {
            ScreenVert *tmp;
            count = clip_screen_edge(in_s, count, out_s, edge, cx0, cx1, cy0, cy1);
            tmp = in_s; in_s = out_s; out_s = tmp;
        }
        if (count < 3u)
            return;
        ssrc = in_s;
    }

    if (ctx->shade_model == GL_FLAT) {
        flat_argb = (flags == 0u)
                        ? pack_argb(provoking->r, provoking->g, provoking->b)
                        : pack_argba(provoking->r, provoking->g, provoking->b, provoking->a);
    }

    {
        int rgb_mask = color_write_rgb_mask(ctx);
        int lop = active_logic_op(ctx);
        unsigned *snap = NULL;
        int sx0 = 0, sy0 = 0, sw = 0, sh = 0;

        if (lop >= 0 && lop != (int)GL_COPY) {
            if (lop == (int)GL_NOOP) {
                rgb_mask = 0;
            } else if (ctx->depth_test_enabled || ctx->alpha_test || (flags & G9_TEX)) {
                set_error(ctx, GL_INVALID_OPERATION);
                return;
            } else {
                for (i = 1u; i + 1u < count; i++) {
                    submit_logic_op_tri(ctx, &ssrc[0], &ssrc[i], &ssrc[i + 1u],
                                        cx0, cy0, cx1, cy1, rgb_mask, (GLenum)lop, flat_argb);
                }
                return;
            }
        }

        if (rgb_mask == 0) {
            if (!ctx->depth_test_enabled || !ctx->depth_mask)
                return;
            if (!ctx->alpha_test) {
                /* Hardware Z-prepass: G9_BLEND with alpha=0 preserves RGB bit-for-bit. */
                unsigned zflags = (flags & ~(G9_TEX | G9_REPLACE | G9_REPEAT_U | G9_REPEAT_V |
                                             0x0c000000u)) | G9_BLEND;
                for (i = 1u; i + 1u < count; i++) {
                    ScreenVert zv0 = ssrc[0], zv1 = ssrc[i], zv2 = ssrc[i + 1u];
                    zv0.a = 0.0f; zv1.a = 0.0f; zv2.a = 0.0f;
                    submit_g9_tri_subdiv(ctx, &zv0, &zv1, &zv2, cx0, cy0, cx1, cy1,
                                         zflags, 0x00000000u, 0);
                }
                return;
            }
            if (!snapshot_clip_box(ctx, &snap, &sx0, &sy0, &sw, &sh))
                return;
        } else if (rgb_mask != 7) {
            if (!snapshot_clip_box(ctx, &snap, &sx0, &sy0, &sw, &sh))
                return;
        }

        for (i = 1u; i + 1u < count; i++) {
            const ScreenVert *sv[3];
            unsigned k;

            sv[0] = &ssrc[0];
            sv[1] = &ssrc[i];
            sv[2] = &ssrc[i + 1u];
            if (game_submit_stippled_triangle(ctx, sv[0], sv[1], sv[2], cx0, cy0,
                                              cx1, cy1, flags, flat_argb))
                continue;

            if (flags == 0u) {
                G9Vertex tri[3];
                for (k = 0u; k < 3u; k++) {
                    float tx = sv[k]->x;
                    float ty = sv[k]->y;
                    if (tx < cx0) tx = cx0;
                    if (tx > cx1) tx = cx1;
                    if (ty < cy0) ty = cy0;
                    if (ty > cy1) ty = cy1;
                    tri[k].x = tx;
                    tri[k].y = ty;
                    tri[k].z = clamp01f(sv[k]->z);
                    tri[k].argb = (ctx->shade_model == GL_FLAT)
                                      ? flat_argb
                                      : pack_argb(sv[k]->r, sv[k]->g, sv[k]->b);
                }
                if (!g9_triangle(tri))
                    set_error(ctx, GL_INVALID_OPERATION);
            } else {
                submit_g9_tri_subdiv(ctx, sv[0], sv[1], sv[2], cx0, cy0, cx1, cy1,
                                     flags, flat_argb, 0);
            }
        }

        if (snap)
            apply_masked_or_logic_restore(ctx, snap, sx0, sy0, sw, sh, rgb_mask, -1);
    }
}

static void submit_triangle(G9GlContext *ctx,
                            const ClipVert *c0,
                            const ClipVert *c1,
                            const ClipVert *c2,
                            const ClipVert *provoking) {
    submit_triangle_ex(ctx, c0, c1, c2, provoking,
                       c0->edge_flag, c1->edge_flag, c2->edge_flag);
}

static void native_begin(G9GlContext *);
static void native_replay(G9GlContext *);
static int native_append(G9GlContext *,float,float,float,float);
static void native_end(G9GlContext *);

static void emit_vertex(G9GlContext *ctx, float x, float y, float z, float w) {
    ClipVert v;
    const float *m;
    const float *mv;
    float obj[4], eye[4], tc[4];

    if (!ctx || !ctx->in_begin)
        return;

    if (ctx->capture_vertices) {
        if (native_append(ctx,x,y,z,w)) return;
        native_replay(ctx);
    }

    obj[0] = x; obj[1] = y; obj[2] = z; obj[3] = w;
    mv = ctx->mv_stack[ctx->mv_top];
    eye[0] = mv[0] * x + mv[4] * y + mv[8]  * z + mv[12] * w;
    eye[1] = mv[1] * x + mv[5] * y + mv[9]  * z + mv[13] * w;
    eye[2] = mv[2] * x + mv[6] * y + mv[10] * z + mv[14] * w;
    eye[3] = mv[3] * x + mv[7] * y + mv[11] * z + mv[15] * w;

    m = ctx->mvp;
    v.x = m[0] * x + m[4] * y + m[8]  * z + m[12] * w;
    v.y = m[1] * x + m[5] * y + m[9]  * z + m[13] * w;
    v.z = m[2] * x + m[6] * y + m[10] * z + m[14] * w;
    v.w = m[3] * x + m[7] * y + m[11] * z + m[15] * w;
    v.ex = eye[0]; v.ey = eye[1]; v.ez = eye[2]; v.ew = eye[3];

    v.r = clamp01f(ctx->cur_color[0]);
    v.g = clamp01f(ctx->cur_color[1]);
    v.b = clamp01f(ctx->cur_color[2]);
    v.a = clamp01f(ctx->cur_color[3]);
    v.fog = 1.0f;
    v.edge_flag = ctx->cur_edge_flag;

    light_vertex(ctx, &v, obj, ctx->cur_normal);
    compute_vertex_texcoord(ctx, obj, eye, tc);

    if (tc[3] == 1.0f) {
        v.u = tc[0];
        v.v = tc[1];
    } else if (is_finite_f(tc[3]) && (tc[3] > 1.0e-30f || tc[3] < -1.0e-30f)) {
        float inv_q = 1.0f / tc[3];
        v.u = tc[0] * inv_q;
        v.v = tc[1] * inv_q;
    } else {
        v.u = tc[0];
        v.v = tc[1];
    }

    switch (ctx->prim_mode) {
    case GL_POINTS:
        submit_point(ctx, &v);
        break;
    case GL_LINES:
        if (ctx->prim_count) {
            game_line_stipple_reset();
            sf_reset_line_flag();
            submit_line(ctx, &ctx->v_buf[0], &v);
            ctx->prim_count = 0u;
        } else {
            ctx->v_buf[0] = v;
            ctx->prim_count = 1u;
        }
        break;
    case GL_LINE_LOOP:
    case GL_LINE_STRIP:
        if (ctx->prim_count == 0u) {
            ctx->v_first = v;
            ctx->prim_count = 1u;
        } else {
            submit_line(ctx, &ctx->v_buf[0], &v);
            ctx->prim_count = 2u;
        }
        ctx->v_buf[0] = v;
        break;
    case GL_TRIANGLES:
        ctx->v_buf[ctx->prim_count++] = v;
        if (ctx->prim_count == 3u) {
            submit_triangle(ctx, &ctx->v_buf[0], &ctx->v_buf[1], &ctx->v_buf[2], &ctx->v_buf[2]);
            ctx->prim_count = 0u;
        }
        break;

    case GL_TRIANGLE_STRIP:
        if (ctx->prim_count < 2u) {
            ctx->v_buf[ctx->prim_count++] = v;
        } else {
            if (ctx->strip_parity == 0u)
                submit_triangle_ex(ctx, &ctx->v_buf[0], &ctx->v_buf[1], &v, &v, 1, 1, 1);
            else
                submit_triangle_ex(ctx, &ctx->v_buf[1], &ctx->v_buf[0], &v, &v, 1, 1, 1);
            ctx->strip_parity ^= 1u;
            ctx->v_buf[0] = ctx->v_buf[1];
            ctx->v_buf[1] = v;
        }
        break;

    case GL_TRIANGLE_FAN:
        if (ctx->prim_count == 0u) {
            ctx->v_first = v;
            ctx->prim_count = 1u;
        } else if (ctx->prim_count == 1u) {
            ctx->v_buf[0] = v;
            ctx->prim_count = 2u;
        } else {
            submit_triangle_ex(ctx, &ctx->v_first, &ctx->v_buf[0], &v, &v, 1, 1, 1);
            ctx->v_buf[0] = v;
        }
        break;

    case GL_POLYGON:
        if (ctx->prim_count == 0u) {
            ctx->v_first = v;
            ctx->prim_count = 1u;
        } else if (ctx->prim_count == 1u) {
            ctx->v_buf[0] = v;
            ctx->prim_count = 2u;
        } else {
            /* OpenGL 1.1 Table 2.6: provoking vertex for GL_POLYGON is vertex 0. */
            int first_edge = (ctx->prim_count == 2u) ? ctx->v_first.edge_flag : 0;
            submit_triangle_ex(ctx, &ctx->v_first, &ctx->v_buf[0], &v, &ctx->v_first,
                               first_edge, ctx->v_buf[0].edge_flag, 0);
            ctx->v_buf[0] = v;
            ctx->prim_count = 3u;
        }
        break;

    case GL_QUADS:
        ctx->v_buf[ctx->prim_count++] = v;
        if (ctx->prim_count == 4u) {
            submit_triangle_ex(ctx, &ctx->v_buf[0], &ctx->v_buf[1], &ctx->v_buf[2], &ctx->v_buf[3],
                               ctx->v_buf[0].edge_flag, ctx->v_buf[1].edge_flag, 0);
            submit_triangle_ex(ctx, &ctx->v_buf[0], &ctx->v_buf[2], &ctx->v_buf[3], &ctx->v_buf[3],
                               0, ctx->v_buf[2].edge_flag, ctx->v_buf[3].edge_flag);
            ctx->prim_count = 0u;
        }
        break;

    case GL_QUAD_STRIP:
        ctx->v_buf[ctx->prim_count++] = v;
        if (ctx->prim_count == 4u) {
            submit_triangle_ex(ctx, &ctx->v_buf[0], &ctx->v_buf[1], &ctx->v_buf[3], &ctx->v_buf[3],
                               1, 1, 0);
            submit_triangle_ex(ctx, &ctx->v_buf[0], &ctx->v_buf[3], &ctx->v_buf[2], &ctx->v_buf[3],
                               0, 1, 1);
            ctx->v_buf[0] = ctx->v_buf[2];
            ctx->v_buf[1] = ctx->v_buf[3];
            ctx->prim_count = 2u;
        }
        break;

    default:
        break;
    }
}

#define G9GL_ARRAYS_IMPL
#include "arrays.h"

/* ---- Known unsupported capability classification ---- */

static int is_known_unsupported_cap(GLenum cap) {
    switch (cap) {
    case GL_LINE_SMOOTH:
    case GL_POINT_SMOOTH:
    case GL_POLYGON_SMOOTH:
    case GL_STENCIL_TEST:
        return 1;
    default:
        return 0;
    }
}

/* =========================================================================
 * WGL Context, Pixel Format, Presentation & App-Local Offscreen API
 * ========================================================================= */

static int detect_double_buffer(HDC hdc) {
    PIXELFORMATDESCRIPTOR pfd;
    int gdi_pf;
    int dbl = 0;

    if (g_pf_index > 0 && g_pf_hdc == hdc)
        return g_pf_double_buffer;

    if (!g_in_gdi_pf_query) {
        g_in_gdi_pf_query = 1;
        gdi_pf = GetPixelFormat(hdc);
        if (gdi_pf > 0) {
            zero_bytes(&pfd, (unsigned)sizeof(pfd));
            pfd.nSize = (WORD)sizeof(pfd);
            pfd.nVersion = 1;
            if (DescribePixelFormat(hdc, gdi_pf, (UINT)sizeof(pfd), &pfd) > 0)
                dbl = (pfd.dwFlags & PFD_DOUBLEBUFFER) ? 1 : 0;
        }
        g_in_gdi_pf_query = 0;
    }
    return dbl;
}

int WINAPI wglChoosePixelFormat(HDC hdc, CONST PIXELFORMATDESCRIPTOR *ppfd) {
    if (!hdc || !ppfd || ppfd->nSize < sizeof(PIXELFORMATDESCRIPTOR)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (ppfd->iPixelType != PFD_TYPE_RGBA) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return 0;
    }
    return 1;
}

int WINAPI wglDescribePixelFormat(HDC hdc, int iPixelFormat, UINT nBytes,
                                  LPPIXELFORMATDESCRIPTOR ppfd) {
    if (!hdc) {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    if (ppfd != NULL) {
        if (nBytes < sizeof(PIXELFORMATDESCRIPTOR) || iPixelFormat <= 0) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return 0;
        }
        if (iPixelFormat != 1) {
            int res = 0;
            if (!g_in_gdi_pf_query) {
                g_in_gdi_pf_query = 1;
                if ((g_pf_index == iPixelFormat && g_pf_hdc == hdc) ||
                    GetPixelFormat(hdc) == iPixelFormat) {
                    res = DescribePixelFormat(hdc, iPixelFormat, nBytes, ppfd);
                }
                g_in_gdi_pf_query = 0;
            }
            if (res > 0)
                return res;
            SetLastError(ERROR_INVALID_PARAMETER);
            return 0;
        }
        zero_bytes(ppfd, (unsigned)sizeof(*ppfd));
        ppfd->nSize = (WORD)sizeof(PIXELFORMATDESCRIPTOR);
        ppfd->nVersion = 1;
        ppfd->dwFlags = PFD_DRAW_TO_WINDOW | PFD_DRAW_TO_BITMAP |
                        PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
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
    return 1;
}

int WINAPI wglGetPixelFormat(HDC hdc) {
    int pf = 0;
    if (!hdc) {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    if (g_pf_index > 0 && g_pf_hdc == hdc)
        return g_pf_index;
    if (!g_in_gdi_pf_query) {
        g_in_gdi_pf_query = 1;
        pf = GetPixelFormat(hdc);
        g_in_gdi_pf_query = 0;
    }
    return pf;
}

BOOL WINAPI wglSetPixelFormat(HDC hdc, int iPixelFormat,
                              CONST PIXELFORMATDESCRIPTOR *ppfd) {
    PIXELFORMATDESCRIPTOR gdi_pfd;
    int dbl;

    if (!hdc || iPixelFormat <= 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (iPixelFormat == 1) {
        dbl = (ppfd && (ppfd->dwFlags & PFD_DOUBLEBUFFER)) ? 1 : 0;
    } else {
        int desc_ok = 0;
        zero_bytes(&gdi_pfd, (unsigned)sizeof(gdi_pfd));
        gdi_pfd.nSize = (WORD)sizeof(gdi_pfd);
        gdi_pfd.nVersion = 1;
        if (!g_in_gdi_pf_query) {
            g_in_gdi_pf_query = 1;
            desc_ok = (DescribePixelFormat(hdc, iPixelFormat, (UINT)sizeof(gdi_pfd), &gdi_pfd) > 0) ? 1 : 0;
            g_in_gdi_pf_query = 0;
        }
        if (!desc_ok) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        dbl = ppfd ? ((ppfd->dwFlags & PFD_DOUBLEBUFFER) ? 1 : 0)
                   : ((gdi_pfd.dwFlags & PFD_DOUBLEBUFFER) ? 1 : 0);
    }
    g_pf_hdc = hdc;
    g_pf_index = iPixelFormat;
    g_pf_double_buffer = dbl;
    return TRUE;
}

HGLRC WINAPI wglCreateContext(HDC hdc) {
    unsigned w = 0u, h = 0u;
    int dbl;

    if (!hdc) {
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
    if (!g9_begin(w, h)) {
        SetLastError(ERROR_GEN_FAILURE);
        return NULL;
    }

    dbl = detect_double_buffer(hdc);
    init_context_state(&g_ctx, w, h, hdc, 0, dbl);
    return (HGLRC)&g_ctx;
}

HGLRC WINAPI g9glCreateOffscreenContext(unsigned width, unsigned height) {
    if (g_ctx.allocated) {
        SetLastError(ERROR_BUSY);
        return NULL;
    }
    if (width == 0u || width > G9GL_MAX_W || height == 0u || height > G9GL_MAX_H) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!g9_begin(width, height)) {
        SetLastError(ERROR_GEN_FAILURE);
        return NULL;
    }
    init_context_state(&g_ctx, width, height, NULL, 1, 0);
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
    return TRUE;
}

BOOL WINAPI wglMakeCurrent(HDC hdc, HGLRC hglrc) {
    if (hdc == NULL && hglrc == NULL) {
        if (g_current && g_current->owner_thread == GetCurrentThreadId())
            g_current = NULL;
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
    if (hdc == NULL && !g_ctx.offscreen) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    g_ctx.hdc = hdc;
    g_current = &g_ctx;
    return TRUE;
}

HGLRC WINAPI wglGetCurrentContext(VOID) {
    G9GlContext *ctx = active_ctx();
    return ctx ? (HGLRC)ctx : NULL;
}

HDC WINAPI wglGetCurrentDC(VOID) {
    G9GlContext *ctx = active_ctx();
    return ctx ? ctx->hdc : NULL;
}

PROC WINAPI wglGetProcAddress(LPCSTR name) {
    (void)name;
    SetLastError(ERROR_PROC_NOT_FOUND);
    return NULL;
}

BOOL WINAPI wglSwapBuffers(HDC hdc) {
    G9GlContext *ctx = active_ctx();
    if (!hdc || !ctx) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return FALSE;
    }
    return g9_present((void *)hdc, 0, 0) ? TRUE : FALSE;
}

BOOL WINAPI g9glPresentOverlay(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return FALSE;
    }
    return g9_present(NULL, 0, 0) ? TRUE : FALSE;
}

/* =========================================================================
 * OpenGL 1.1 Core Implementation
 * ========================================================================= */

GLenum APIENTRY glGetError(void) {
    G9GlContext *ctx = active_ctx();
    GLenum err;
    if (!ctx)
        return GL_NO_ERROR;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return GL_NO_ERROR;
    }
    err = ctx->error;
    ctx->error = GL_NO_ERROR;
    return err;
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
        return (const GLubyte *)"Glass9x";
    case GL_RENDERER:
        return (const GLubyte *)g9_renderer();
    case GL_VERSION:
        return (const GLubyte *)"1.1 Glass9x-Subset";
    case GL_EXTENSIONS:
        return (const GLubyte *)"GL_EXT_bgra";
    default:
        set_error(ctx, GL_INVALID_ENUM);
        return NULL;
    }
}

void APIENTRY glViewport(GLint x, GLint y, GLsizei width, GLsizei height) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_i4(G9DL_VIEWPORT, x, y, (GLint)width, (GLint)height);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (width < 0 || height < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if ((unsigned)width > G9GL_MAX_W) width = (GLsizei)G9GL_MAX_W;
    if ((unsigned)height > G9GL_MAX_H) height = (GLsizei)G9GL_MAX_H;
    ctx->vp_x = x;
    ctx->vp_y = y;
    ctx->vp_w = width;
    ctx->vp_h = height;
}

void APIENTRY glDepthRange(GLclampd zNear, GLclampd zFar) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f2(G9DL_DEPTH_RANGE, (float)zNear, (float)zFar);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->depth_near = clamp01f((float)zNear);
    ctx->depth_far = clamp01f((float)zFar);
}

void APIENTRY glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_i4(G9DL_SCISSOR, x, y, (GLint)width, (GLint)height);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (width < 0 || height < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    ctx->sc_x = x;
    ctx->sc_y = y;
    ctx->sc_w = width;
    ctx->sc_h = height;
}

void APIENTRY glClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_CLEAR_COLOR, red, green, blue, alpha);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->clear_rgba[0] = clamp01f(red);
    ctx->clear_rgba[1] = clamp01f(green);
    ctx->clear_rgba[2] = clamp01f(blue);
    ctx->clear_rgba[3] = clamp01f(alpha);
    ctx->clear_argb = pack_argb(ctx->clear_rgba[0], ctx->clear_rgba[1], ctx->clear_rgba[2]);
}

void APIENTRY glClearIndex(GLfloat c) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f1(G9DL_CLEAR_INDEX, c);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->clear_index = c;
}

void APIENTRY glClearAccum(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_CLEAR_ACCUM, red, green, blue, alpha);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->accum_clear[0] = (red < -1.0f) ? -1.0f : (red > 1.0f ? 1.0f : (red == red ? red : 0.0f));
    ctx->accum_clear[1] = (green < -1.0f) ? -1.0f : (green > 1.0f ? 1.0f : (green == green ? green : 0.0f));
    ctx->accum_clear[2] = (blue < -1.0f) ? -1.0f : (blue > 1.0f ? 1.0f : (blue == blue ? blue : 0.0f));
    ctx->accum_clear[3] = (alpha < -1.0f) ? -1.0f : (alpha > 1.0f ? 1.0f : (alpha == alpha ? alpha : 0.0f));
}

void APIENTRY glAccum(GLenum op, GLfloat value) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1f1(G9DL_ACCUM, op, value);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (op != GL_ACCUM && op != GL_LOAD && op != GL_ADD &&
        op != GL_MULT && op != GL_RETURN) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    /* OpenGL 1.1 Section 4.2.4: glAccum generates GL_INVALID_OPERATION when
     * the context has no accumulation buffer (GL_ACCUM_*_BITS == 0). */
    set_error(ctx, GL_INVALID_OPERATION);
}

void APIENTRY glClearStencil(GLint s) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_i1(G9DL_CLEAR_STENCIL, s);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->stencil_clear = s;
}

void APIENTRY glStencilFunc(GLenum func, GLint ref, GLuint mask) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u3(G9DL_STENCIL_FUNC, func, (GLuint)ref, mask);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (func < GL_NEVER || func > GL_ALWAYS) { set_error(ctx, GL_INVALID_ENUM); return; }
    ctx->stencil_func = func;
    ctx->stencil_ref = ref;
    ctx->stencil_value_mask = mask;
}

void APIENTRY glStencilMask(GLuint mask) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_STENCIL_MASK, mask);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->stencil_write_mask = mask;
}

static int valid_stencil_op(GLenum op) {
    return op == GL_KEEP || op == GL_ZERO || op == GL_REPLACE ||
           op == GL_INCR || op == GL_DECR || op == GL_INVERT;
}

void APIENTRY glStencilOp(GLenum fail, GLenum zfail, GLenum zpass) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u3(G9DL_STENCIL_OP, fail, zfail, zpass);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!valid_stencil_op(fail) || !valid_stencil_op(zfail) || !valid_stencil_op(zpass)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    ctx->stencil_fail = fail;
    ctx->stencil_zfail = zfail;
    ctx->stencil_zpass = zpass;
}

void APIENTRY glColorMask(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u4(G9DL_COLOR_MASK, red ? 1u : 0u, green ? 1u : 0u,
                     blue ? 1u : 0u, alpha ? 1u : 0u);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->color_mask[0] = (red != GL_FALSE) ? 1 : 0;
    ctx->color_mask[1] = (green != GL_FALSE) ? 1 : 0;
    ctx->color_mask[2] = (blue != GL_FALSE) ? 1 : 0;
    ctx->color_mask[3] = (alpha != GL_FALSE) ? 1 : 0;
}

void APIENTRY glIndexMask(GLuint mask) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_INDEX_MASK, mask);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->index_mask = mask;
}

void APIENTRY glLogicOp(GLenum opcode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_LOGIC_OP, opcode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    switch (opcode) {
    case GL_CLEAR: case GL_SET: case GL_COPY: case GL_COPY_INVERTED:
    case GL_NOOP: case GL_INVERT: case GL_AND: case GL_NAND:
    case GL_OR: case GL_NOR: case GL_XOR: case GL_EQUIV:
    case GL_AND_REVERSE: case GL_AND_INVERTED:
    case GL_OR_REVERSE: case GL_OR_INVERTED:
        ctx->logic_op_mode = opcode;
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glClear(GLbitfield mask) {
    G9GlContext *ctx = active_ctx();
    const GLbitfield known = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT |
                             GL_STENCIL_BUFFER_BIT | GL_ACCUM_BUFFER_BIT;
    const GLbitfield unsupported = GL_STENCIL_BUFFER_BIT | GL_ACCUM_BUFFER_BIT;
    int rgb_mask, want_color, want_depth, full_clear;

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_CLEAR, mask);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if ((mask & ~known) != 0u) { set_error(ctx, GL_INVALID_VALUE); return; }
    if ((mask & unsupported) != 0u) { set_error(ctx, GL_INVALID_OPERATION); return; }

    rgb_mask = color_write_rgb_mask(ctx);
    want_color = (((mask & GL_COLOR_BUFFER_BIT) != 0u) && rgb_mask != 0) ? 1 : 0;
    want_depth = (((mask & GL_DEPTH_BUFFER_BIT) != 0u) && ctx->depth_mask) ? 1 : 0;
    if (!want_color && !want_depth)
        return;

    full_clear = !ctx->scissor_enabled ||
                 (ctx->sc_x <= 0 && ctx->sc_y <= 0 &&
                  (double)ctx->sc_x + (double)ctx->sc_w >= (double)ctx->fb_width &&
                  (double)ctx->sc_y + (double)ctx->sc_h >= (double)ctx->fb_height);

    if (want_color && rgb_mask != 7) {
        float x0, y0, x1, y1;
        if (compute_clip_box_g9(ctx, &x0, &y0, &x1, &y1)) {
            int ix0 = (int)x0, iy0 = (int)y0, ix1 = (int)x1, iy1 = (int)y1;
            int py, px;
            ctx->gpu_tex_valid = 0;
            for (py = iy0; py < iy1; py++) {
                for (px = ix0; px < ix1; px++) {
                    unsigned old_px = 0xFF000000u, out_px;
                    (void)g9_read((unsigned)px, (unsigned)py, &old_px);
                    out_px = merge_rgb_mask(ctx->clear_argb, old_px, rgb_mask);
                    (void)g9_blit((unsigned)px, (unsigned)py, 1u, 1u, out_px, NULL, 0u);
                }
            }
        }
        want_color = 0;
        if (!want_depth) return;
    }

    if (full_clear) {
        if (want_color && !g9_clear(ctx->clear_argb))
            set_error(ctx, GL_INVALID_OPERATION);
        if (want_depth && !g9_depth_clear(ctx->clear_depth))
            set_error(ctx, GL_INVALID_OPERATION);
    } else {
        float x0, y0, x1, y1;
        if (compute_clip_box_g9(ctx, &x0, &y0, &x1, &y1)) {
            if (want_color && !want_depth) {
                G9Vertex t1[3], t2[3];
                t1[0].x = x0; t1[0].y = y0; t1[0].z = 0.0f; t1[0].argb = ctx->clear_argb;
                t1[1].x = x1; t1[1].y = y0; t1[1].z = 0.0f; t1[1].argb = ctx->clear_argb;
                t1[2].x = x1; t1[2].y = y1; t1[2].z = 0.0f; t1[2].argb = ctx->clear_argb;

                t2[0].x = x0; t2[0].y = y0; t2[0].z = 0.0f; t2[0].argb = ctx->clear_argb;
                t2[1].x = x1; t2[1].y = y1; t2[1].z = 0.0f; t2[1].argb = ctx->clear_argb;
                t2[2].x = x0; t2[2].y = y1; t2[2].z = 0.0f; t2[2].argb = ctx->clear_argb;

                if (!g9_triangle(t1) || !g9_triangle(t2))
                    set_error(ctx, GL_INVALID_OPERATION);
            } else {
                G9VertexEx t1[3], t2[3];
                unsigned clear_flags = want_color ? G9_ZWRITE : (G9_ZWRITE | G9_BLEND);
                unsigned clear_col = want_color ? ctx->clear_argb : 0x00000000u;
                float cz = ctx->clear_depth;

                t1[0].x = x0; t1[0].y = y0; t1[0].z = cz; t1[0].argb = clear_col; t1[0].u = 0.0f; t1[0].v = 0.0f;
                t1[1].x = x1; t1[1].y = y0; t1[1].z = cz; t1[1].argb = clear_col; t1[1].u = 0.0f; t1[1].v = 0.0f;
                t1[2].x = x1; t1[2].y = y1; t1[2].z = cz; t1[2].argb = clear_col; t1[2].u = 0.0f; t1[2].v = 0.0f;

                t2[0].x = x0; t2[0].y = y0; t2[0].z = cz; t2[0].argb = clear_col; t2[0].u = 0.0f; t2[0].v = 0.0f;
                t2[1].x = x1; t2[1].y = y1; t2[1].z = cz; t2[1].argb = clear_col; t2[1].u = 0.0f; t2[1].v = 0.0f;
                t2[2].x = x0; t2[2].y = y1; t2[2].z = cz; t2[2].argb = clear_col; t2[2].u = 0.0f; t2[2].v = 0.0f;

                if (!g9_triangle_ex(t1, clear_flags) || !g9_triangle_ex(t2, clear_flags))
                    set_error(ctx, GL_INVALID_OPERATION);
            }
        }
    }
}

void APIENTRY glFlush(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!g9_flush()) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!ctx->double_buffer && ctx->hdc != NULL)
        (void)g9_present((void *)ctx->hdc, 0, 0);
}

void APIENTRY glFinish(void) {
    glFlush();
}

void APIENTRY glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height,
                           GLenum format, GLenum type, GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    unsigned comps = 0u, tbytes = 0u, stride;
    GLsizei row, col;
    unsigned char *base;

    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (width < 0 || height < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (!px_validate_format_type(ctx, format, type, 0, &comps, &tbytes))
        return;
    if (width == 0 || height == 0)
        return;
    if (!pixels) { set_error(ctx, GL_INVALID_VALUE); return; }

    base = (unsigned char *)pixels;
    stride = px_row_stride_bytes(&ctx->pack, (unsigned)width, comps, tbytes);

    /* Fast path for default pack store + identity pixel transfer + GL_UNSIGNED_BYTE. */
    if (type == GL_UNSIGNED_BYTE && px_store_is_default(&ctx->pack) &&
        px_transfer_is_identity() &&
        (format == GL_RGB || format == GL_RGBA ||
         format == GL_BGR_EXT || format == GL_BGRA_EXT)) {
        for (row = 0; row < height; row++) {
            GLint gl_y = y + row;
            unsigned char *dst_row = base + (unsigned)row * stride;
            if (gl_y < 0 || gl_y >= (GLint)ctx->fb_height)
                continue;
            for (col = 0; col < width; col++) {
                GLint gl_x = x + col;
                unsigned argb = 0u;
                unsigned char *p;
                unsigned char r, g, b;
                if (gl_x < 0 || gl_x >= (GLint)ctx->fb_width)
                    continue;
                if (!g9_read((unsigned)gl_x, (ctx->fb_height - 1u) - (unsigned)gl_y, &argb)) {
                    set_error(ctx, GL_INVALID_OPERATION);
                    return;
                }
                r = (unsigned char)((argb >> 16) & 0xFFu);
                g = (unsigned char)((argb >> 8) & 0xFFu);
                b = (unsigned char)(argb & 0xFFu);
                p = dst_row + (unsigned)col * comps;
                if (format == GL_RGB) {
                    p[0] = r; p[1] = g; p[2] = b;
                } else if (format == GL_RGBA) {
                    p[0] = r; p[1] = g; p[2] = b; p[3] = 255u;
                } else if (format == GL_BGR_EXT) {
                    p[0] = b; p[1] = g; p[2] = r;
                } else {
                    p[0] = b; p[1] = g; p[2] = r; p[3] = 255u;
                }
            }
        }
        return;
    }

    for (row = 0; row < height; row++) {
        GLint gl_y = y + row;
        unsigned char *dst_row = base + ((unsigned)ctx->pack.skip_rows + (unsigned)row) * stride;
        if (gl_y < 0 || gl_y >= (GLint)ctx->fb_height)
            continue;
        for (col = 0; col < width; col++) {
            GLint gl_x = x + col;
            unsigned argb = 0u;
            if (gl_x < 0 || gl_x >= (GLint)ctx->fb_width)
                continue;
            if (!g9_read((unsigned)gl_x, (ctx->fb_height - 1u) - (unsigned)gl_y, &argb)) {
                set_error(ctx, GL_INVALID_OPERATION);
                return;
            }
            px_pack_pixel(dst_row, (unsigned)col, argb | 0xFF000000u,
                          format, type, &ctx->pack, 1);
        }
    }
}

/* ---- Immediate-mode begin/end, colors, normals, texcoords, vertices, rect ---- */

void APIENTRY glBegin(GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_BEGIN, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    switch (mode) {
    case GL_TRIANGLES:
    case GL_TRIANGLE_STRIP:
    case GL_TRIANGLE_FAN:
    case GL_QUADS:
    case GL_QUAD_STRIP:
    case GL_POLYGON:
    case GL_POINTS:
    case GL_LINES:
    case GL_LINE_LOOP:
    case GL_LINE_STRIP:
        game_line_stipple_reset();
        sf_reset_line_flag();
        update_mvp(ctx);
        ctx->in_begin = 1;
        ctx->prim_mode = mode;
        ctx->prim_count = 0u;
        ctx->strip_parity = 0u;
        native_begin(ctx);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glEnd(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_op0(G9DL_END);
        if (!dlist_exec_also()) return;
    }
    if (!ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    native_end(ctx);
    if (ctx->prim_mode == GL_LINE_LOOP && ctx->prim_count == 2u) {
        submit_line(ctx, &ctx->v_buf[0], &ctx->v_first);
    } else if (ctx->prim_mode == GL_POLYGON && ctx->prim_count >= 3u &&
               (ctx->poly_mode_front == GL_LINE || ctx->poly_mode_back == GL_LINE ||
                ctx->poly_mode_front == GL_POINT || ctx->poly_mode_back == GL_POINT)) {
        /* Close final polygon edge (v_last -> v_first) in wireframe/point mode. */
        if (ctx->v_buf[0].edge_flag) {
            if (ctx->poly_mode_front == GL_LINE || ctx->poly_mode_back == GL_LINE)
                submit_line(ctx, &ctx->v_buf[0], &ctx->v_first);
            else
                submit_point(ctx, &ctx->v_buf[0]);
        }
    }
    ctx->in_begin = 0;
    ctx->prim_count = 0u;
    ctx->strip_parity = 0u;
}

/* Normalized integer helpers (Khronos OpenGL 1.1 Table 2.6). */
static GLfloat norm_i8(GLbyte v)   { return (GLfloat)((double)(2 * (int)v + 1) / 255.0); }
static GLfloat norm_u8(GLubyte v)  { return (GLfloat)((double)v / 255.0); }
static GLfloat norm_i16(GLshort v) { return (GLfloat)((double)(2 * (int)v + 1) / 65535.0); }
static GLfloat norm_u16(GLushort v){ return (GLfloat)((double)v / 65535.0); }
static GLfloat norm_i32(GLint v)   { return (GLfloat)((2.0 * (double)v + 1.0) / 4294967295.0); }
static GLfloat norm_u32(GLuint v)  { return (GLfloat)(g9gl_arr_u32_to_double(v) / 4294967295.0); }

void APIENTRY glColor4f(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_COLOR4F, red, green, blue, alpha);
        if (!dlist_exec_also()) return;
    }
    ctx->cur_color[0] = red;
    ctx->cur_color[1] = green;
    ctx->cur_color[2] = blue;
    ctx->cur_color[3] = alpha;
    light_color_material_sync(ctx->cur_color);
}

void APIENTRY glColor3f(GLfloat red, GLfloat green, GLfloat blue) {
    glColor4f(red, green, blue, 1.0f);
}
void APIENTRY glColor3fv(const GLfloat *v) { if (v) glColor4f(v[0], v[1], v[2], 1.0f); }
void APIENTRY glColor4fv(const GLfloat *v) { if (v) glColor4f(v[0], v[1], v[2], v[3]); }
void APIENTRY glColor3d(GLdouble r, GLdouble g, GLdouble b) { glColor4f((GLfloat)r, (GLfloat)g, (GLfloat)b, 1.0f); }
void APIENTRY glColor3dv(const GLdouble *v) { if (v) glColor4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void APIENTRY glColor4d(GLdouble r, GLdouble g, GLdouble b, GLdouble a) { glColor4f((GLfloat)r, (GLfloat)g, (GLfloat)b, (GLfloat)a); }
void APIENTRY glColor4dv(const GLdouble *v) { if (v) glColor4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void APIENTRY glColor3b(GLbyte r, GLbyte g, GLbyte b) { glColor4f(norm_i8(r), norm_i8(g), norm_i8(b), 1.0f); }
void APIENTRY glColor3bv(const GLbyte *v) { if (v) glColor3b(v[0], v[1], v[2]); }
void APIENTRY glColor4b(GLbyte r, GLbyte g, GLbyte b, GLbyte a) { glColor4f(norm_i8(r), norm_i8(g), norm_i8(b), norm_i8(a)); }
void APIENTRY glColor4bv(const GLbyte *v) { if (v) glColor4b(v[0], v[1], v[2], v[3]); }
void APIENTRY glColor3ub(GLubyte r, GLubyte g, GLubyte b) { glColor4f(norm_u8(r), norm_u8(g), norm_u8(b), 1.0f); }
void APIENTRY glColor3ubv(const GLubyte *v) { if (v) glColor3ub(v[0], v[1], v[2]); }
void APIENTRY glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) { glColor4f(norm_u8(r), norm_u8(g), norm_u8(b), norm_u8(a)); }
void APIENTRY glColor4ubv(const GLubyte *v) { if (v) glColor4ub(v[0], v[1], v[2], v[3]); }
void APIENTRY glColor3s(GLshort r, GLshort g, GLshort b) { glColor4f(norm_i16(r), norm_i16(g), norm_i16(b), 1.0f); }
void APIENTRY glColor3sv(const GLshort *v) { if (v) glColor3s(v[0], v[1], v[2]); }
void APIENTRY glColor4s(GLshort r, GLshort g, GLshort b, GLshort a) { glColor4f(norm_i16(r), norm_i16(g), norm_i16(b), norm_i16(a)); }
void APIENTRY glColor4sv(const GLshort *v) { if (v) glColor4s(v[0], v[1], v[2], v[3]); }
void APIENTRY glColor3us(GLushort r, GLushort g, GLushort b) { glColor4f(norm_u16(r), norm_u16(g), norm_u16(b), 1.0f); }
void APIENTRY glColor3usv(const GLushort *v) { if (v) glColor3us(v[0], v[1], v[2]); }
void APIENTRY glColor4us(GLushort r, GLushort g, GLushort b, GLushort a) { glColor4f(norm_u16(r), norm_u16(g), norm_u16(b), norm_u16(a)); }
void APIENTRY glColor4usv(const GLushort *v) { if (v) glColor4us(v[0], v[1], v[2], v[3]); }
void APIENTRY glColor3i(GLint r, GLint g, GLint b) { glColor4f(norm_i32(r), norm_i32(g), norm_i32(b), 1.0f); }
void APIENTRY glColor3iv(const GLint *v) { if (v) glColor3i(v[0], v[1], v[2]); }
void APIENTRY glColor4i(GLint r, GLint g, GLint b, GLint a) { glColor4f(norm_i32(r), norm_i32(g), norm_i32(b), norm_i32(a)); }
void APIENTRY glColor4iv(const GLint *v) { if (v) glColor4i(v[0], v[1], v[2], v[3]); }
void APIENTRY glColor3ui(GLuint r, GLuint g, GLuint b) { glColor4f(norm_u32(r), norm_u32(g), norm_u32(b), 1.0f); }
void APIENTRY glColor3uiv(const GLuint *v) { if (v) glColor3ui(v[0], v[1], v[2]); }
void APIENTRY glColor4ui(GLuint r, GLuint g, GLuint b, GLuint a) { glColor4f(norm_u32(r), norm_u32(g), norm_u32(b), norm_u32(a)); }
void APIENTRY glColor4uiv(const GLuint *v) { if (v) glColor4ui(v[0], v[1], v[2], v[3]); }

void APIENTRY glEdgeFlag(GLboolean flag) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_EDGE_FLAG, (flag != GL_FALSE) ? 1u : 0u);
        if (!dlist_exec_also()) return;
    }
    ctx->cur_edge_flag = (flag != GL_FALSE) ? 1 : 0;
}

void APIENTRY glEdgeFlagv(const GLboolean *flag) {
    if (flag) glEdgeFlag(flag[0]);
}

void APIENTRY glIndexf(GLfloat c) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f1(G9DL_INDEXF, c);
        if (!dlist_exec_also()) return;
    }
    ctx->cur_index = c;
}
void APIENTRY glIndexfv(const GLfloat *c) { if (c) glIndexf(c[0]); }
void APIENTRY glIndexd(GLdouble c) { glIndexf((GLfloat)c); }
void APIENTRY glIndexdv(const GLdouble *c) { if (c) glIndexf((GLfloat)c[0]); }
void APIENTRY glIndexi(GLint c) { glIndexf((GLfloat)c); }
void APIENTRY glIndexiv(const GLint *c) { if (c) glIndexf((GLfloat)c[0]); }
void APIENTRY glIndexs(GLshort c) { glIndexf((GLfloat)c); }
void APIENTRY glIndexsv(const GLshort *c) { if (c) glIndexf((GLfloat)c[0]); }
void APIENTRY glIndexub(GLubyte c) { glIndexf((GLfloat)c); }
void APIENTRY glIndexubv(const GLubyte *c) { if (c) glIndexf((GLfloat)c[0]); }

void APIENTRY glNormal3f(GLfloat nx, GLfloat ny, GLfloat nz) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f3(G9DL_NORMAL3F, nx, ny, nz);
        if (!dlist_exec_also()) return;
    }
    ctx->cur_normal[0] = nx;
    ctx->cur_normal[1] = ny;
    ctx->cur_normal[2] = nz;
}
void APIENTRY glNormal3fv(const GLfloat *v) { if (v) glNormal3f(v[0], v[1], v[2]); }
void APIENTRY glNormal3d(GLdouble nx, GLdouble ny, GLdouble nz) { glNormal3f((GLfloat)nx, (GLfloat)ny, (GLfloat)nz); }
void APIENTRY glNormal3dv(const GLdouble *v) { if (v) glNormal3f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2]); }
void APIENTRY glNormal3b(GLbyte nx, GLbyte ny, GLbyte nz) { glNormal3f(norm_i8(nx), norm_i8(ny), norm_i8(nz)); }
void APIENTRY glNormal3bv(const GLbyte *v) { if (v) glNormal3b(v[0], v[1], v[2]); }
void APIENTRY glNormal3s(GLshort nx, GLshort ny, GLshort nz) { glNormal3f(norm_i16(nx), norm_i16(ny), norm_i16(nz)); }
void APIENTRY glNormal3sv(const GLshort *v) { if (v) glNormal3s(v[0], v[1], v[2]); }
void APIENTRY glNormal3i(GLint nx, GLint ny, GLint nz) { glNormal3f(norm_i32(nx), norm_i32(ny), norm_i32(nz)); }
void APIENTRY glNormal3iv(const GLint *v) { if (v) glNormal3i(v[0], v[1], v[2]); }

void APIENTRY glTexCoord4f(GLfloat s, GLfloat t, GLfloat r, GLfloat q) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_TEXCOORD4F, s, t, r, q);
        if (!dlist_exec_also()) return;
    }
    ctx->cur_texcoord[0] = s;
    ctx->cur_texcoord[1] = t;
    ctx->cur_texcoord[2] = r;
    ctx->cur_texcoord[3] = q;
}
void APIENTRY glTexCoord1f(GLfloat s) { glTexCoord4f(s, 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord1fv(const GLfloat *v) { if (v) glTexCoord4f(v[0], 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord1d(GLdouble s) { glTexCoord4f((GLfloat)s, 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord1dv(const GLdouble *v) { if (v) glTexCoord4f((GLfloat)v[0], 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord1i(GLint s) { glTexCoord4f((GLfloat)s, 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord1iv(const GLint *v) { if (v) glTexCoord4f((GLfloat)v[0], 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord1s(GLshort s) { glTexCoord4f((GLfloat)s, 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord1sv(const GLshort *v) { if (v) glTexCoord4f((GLfloat)v[0], 0.0f, 0.0f, 1.0f); }
void APIENTRY glTexCoord2f(GLfloat s, GLfloat t) { glTexCoord4f(s, t, 0.0f, 1.0f); }
void APIENTRY glTexCoord2fv(const GLfloat *v) { if (v) glTexCoord4f(v[0], v[1], 0.0f, 1.0f); }
void APIENTRY glTexCoord2d(GLdouble s, GLdouble t) { glTexCoord4f((GLfloat)s, (GLfloat)t, 0.0f, 1.0f); }
void APIENTRY glTexCoord2dv(const GLdouble *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f); }
void APIENTRY glTexCoord2i(GLint s, GLint t) { glTexCoord4f((GLfloat)s, (GLfloat)t, 0.0f, 1.0f); }
void APIENTRY glTexCoord2iv(const GLint *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f); }
void APIENTRY glTexCoord2s(GLshort s, GLshort t) { glTexCoord4f((GLfloat)s, (GLfloat)t, 0.0f, 1.0f); }
void APIENTRY glTexCoord2sv(const GLshort *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f); }
void APIENTRY glTexCoord3f(GLfloat s, GLfloat t, GLfloat r) { glTexCoord4f(s, t, r, 1.0f); }
void APIENTRY glTexCoord3fv(const GLfloat *v) { if (v) glTexCoord4f(v[0], v[1], v[2], 1.0f); }
void APIENTRY glTexCoord3d(GLdouble s, GLdouble t, GLdouble r) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, 1.0f); }
void APIENTRY glTexCoord3dv(const GLdouble *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void APIENTRY glTexCoord3i(GLint s, GLint t, GLint r) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, 1.0f); }
void APIENTRY glTexCoord3iv(const GLint *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void APIENTRY glTexCoord3s(GLshort s, GLshort t, GLshort r) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, 1.0f); }
void APIENTRY glTexCoord3sv(const GLshort *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void APIENTRY glTexCoord4fv(const GLfloat *v) { if (v) glTexCoord4f(v[0], v[1], v[2], v[3]); }
void APIENTRY glTexCoord4d(GLdouble s, GLdouble t, GLdouble r, GLdouble q) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, (GLfloat)q); }
void APIENTRY glTexCoord4dv(const GLdouble *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void APIENTRY glTexCoord4i(GLint s, GLint t, GLint r, GLint q) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, (GLfloat)q); }
void APIENTRY glTexCoord4iv(const GLint *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void APIENTRY glTexCoord4s(GLshort s, GLshort t, GLshort r, GLshort q) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, (GLfloat)q); }
void APIENTRY glTexCoord4sv(const GLshort *v) { if (v) glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }

void APIENTRY glVertex4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_VERTEX4F, x, y, z, w);
        if (!dlist_exec_also()) return;
    }
    emit_vertex(ctx, x, y, z, w);
}
void APIENTRY glVertex2f(GLfloat x, GLfloat y) { glVertex4f(x, y, 0.0f, 1.0f); }
void APIENTRY glVertex2fv(const GLfloat *v) { if (v) glVertex4f(v[0], v[1], 0.0f, 1.0f); }
void APIENTRY glVertex3f(GLfloat x, GLfloat y, GLfloat z) { glVertex4f(x, y, z, 1.0f); }
void APIENTRY glVertex3fv(const GLfloat *v) { if (v) glVertex4f(v[0], v[1], v[2], 1.0f); }
void APIENTRY glVertex4fv(const GLfloat *v) { if (v) glVertex4f(v[0], v[1], v[2], v[3]); }
void APIENTRY glVertex2d(GLdouble x, GLdouble y) { glVertex4f((GLfloat)x, (GLfloat)y, 0.0f, 1.0f); }
void APIENTRY glVertex2dv(const GLdouble *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f); }
void APIENTRY glVertex3d(GLdouble x, GLdouble y, GLdouble z) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, 1.0f); }
void APIENTRY glVertex3dv(const GLdouble *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void APIENTRY glVertex4d(GLdouble x, GLdouble y, GLdouble z, GLdouble w) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w); }
void APIENTRY glVertex4dv(const GLdouble *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void APIENTRY glVertex2i(GLint x, GLint y) { glVertex4f((GLfloat)x, (GLfloat)y, 0.0f, 1.0f); }
void APIENTRY glVertex2iv(const GLint *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f); }
void APIENTRY glVertex3i(GLint x, GLint y, GLint z) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, 1.0f); }
void APIENTRY glVertex3iv(const GLint *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void APIENTRY glVertex4i(GLint x, GLint y, GLint z, GLint w) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w); }
void APIENTRY glVertex4iv(const GLint *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void APIENTRY glVertex2s(GLshort x, GLshort y) { glVertex4f((GLfloat)x, (GLfloat)y, 0.0f, 1.0f); }
void APIENTRY glVertex2sv(const GLshort *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f); }
void APIENTRY glVertex3s(GLshort x, GLshort y, GLshort z) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, 1.0f); }
void APIENTRY glVertex3sv(const GLshort *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void APIENTRY glVertex4s(GLshort x, GLshort y, GLshort z, GLshort w) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w); }
void APIENTRY glVertex4sv(const GLshort *v) { if (v) glVertex4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }

void APIENTRY glRectf(GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2) {
    G9GlContext *ctx = active_ctx();
    int saved_pause;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_RECTF, x1, y1, x2, y2);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    saved_pause = dlist_pause(1);
    glBegin(GL_POLYGON);
    glVertex2f(x1, y1);
    glVertex2f(x2, y1);
    glVertex2f(x2, y2);
    glVertex2f(x1, y2);
    glEnd();
    (void)dlist_pause(saved_pause);
}
void APIENTRY glRectd(GLdouble x1, GLdouble y1, GLdouble x2, GLdouble y2) {
    glRectf((GLfloat)x1, (GLfloat)y1, (GLfloat)x2, (GLfloat)y2);
}
void APIENTRY glRecti(GLint x1, GLint y1, GLint x2, GLint y2) {
    glRectf((GLfloat)x1, (GLfloat)y1, (GLfloat)x2, (GLfloat)y2);
}
void APIENTRY glRects(GLshort x1, GLshort y1, GLshort x2, GLshort y2) {
    glRectf((GLfloat)x1, (GLfloat)y1, (GLfloat)x2, (GLfloat)y2);
}
void APIENTRY glRectfv(const GLfloat *v1, const GLfloat *v2) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!v1 || !v2) { set_error(ctx, GL_INVALID_VALUE); return; }
    glRectf(v1[0], v1[1], v2[0], v2[1]);
}
void APIENTRY glRectdv(const GLdouble *v1, const GLdouble *v2) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!v1 || !v2) { set_error(ctx, GL_INVALID_VALUE); return; }
    glRectf((GLfloat)v1[0], (GLfloat)v1[1], (GLfloat)v2[0], (GLfloat)v2[1]);
}
void APIENTRY glRectiv(const GLint *v1, const GLint *v2) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!v1 || !v2) { set_error(ctx, GL_INVALID_VALUE); return; }
    glRectf((GLfloat)v1[0], (GLfloat)v1[1], (GLfloat)v2[0], (GLfloat)v2[1]);
}
void APIENTRY glRectsv(const GLshort *v1, const GLshort *v2) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!v1 || !v2) { set_error(ctx, GL_INVALID_VALUE); return; }
    glRectf((GLfloat)v1[0], (GLfloat)v1[1], (GLfloat)v2[0], (GLfloat)v2[1]);
}

/* ---- Matrix stack & fixed-function transforms (MODELVIEW, PROJECTION, TEXTURE) ---- */

void APIENTRY glMatrixMode(GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_MATRIX_MODE, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (mode == GL_MODELVIEW || mode == GL_PROJECTION || mode == GL_TEXTURE) {
        ctx->matrix_mode = mode;
    } else {
        set_error(ctx, GL_INVALID_ENUM);
    }
}

void APIENTRY glLoadIdentity(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_op0(G9DL_LOAD_IDENTITY);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    identity_mat(current_matrix(ctx));
    mark_matrix_dirty(ctx);
}

void APIENTRY glLoadMatrixf(const GLfloat *m) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        if (m) dlist_rec_mat16(G9DL_LOAD_MATRIXF, m);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!m) { set_error(ctx, GL_INVALID_VALUE); return; }
    copy_mat(current_matrix(ctx), m);
    mark_matrix_dirty(ctx);
}

void APIENTRY glLoadMatrixd(const GLdouble *m) {
    float mf[16];
    unsigned i;
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!m) {
        if (!ctx->in_begin) set_error(ctx, GL_INVALID_VALUE);
        else set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    for (i = 0u; i < 16u; i++) mf[i] = (float)m[i];
    glLoadMatrixf(mf);
}

void APIENTRY glMultMatrixf(const GLfloat *m) {
    G9GlContext *ctx = active_ctx();
    float *cur;
    if (!ctx) return;
    if (dlist_compiling()) {
        if (m) dlist_rec_mat16(G9DL_MULT_MATRIXF, m);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!m) { set_error(ctx, GL_INVALID_VALUE); return; }
    cur = current_matrix(ctx);
    mul_mat(cur, cur, m);
    mark_matrix_dirty(ctx);
}

void APIENTRY glMultMatrixd(const GLdouble *m) {
    float mf[16];
    unsigned i;
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!m) {
        if (!ctx->in_begin) set_error(ctx, GL_INVALID_VALUE);
        else set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    for (i = 0u; i < 16u; i++) mf[i] = (float)m[i];
    glMultMatrixf(mf);
}

void APIENTRY glPushMatrix(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_op0(G9DL_PUSH_MATRIX);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (ctx->matrix_mode == GL_PROJECTION) {
        if (ctx->proj_top + 1u >= G9GL_PROJ_STACK_MAX) {
            set_error(ctx, GL_STACK_OVERFLOW);
            return;
        }
        copy_mat(ctx->proj_stack[ctx->proj_top + 1u], ctx->proj_stack[ctx->proj_top]);
        ctx->proj_top++;
    } else if (ctx->matrix_mode == GL_TEXTURE) {
        if (ctx->tex_top + 1u >= G9GL_TEX_STACK_MAX) {
            set_error(ctx, GL_STACK_OVERFLOW);
            return;
        }
        copy_mat(ctx->tex_stack[ctx->tex_top + 1u], ctx->tex_stack[ctx->tex_top]);
        ctx->tex_top++;
    } else {
        if (ctx->mv_top + 1u >= G9GL_MV_STACK_MAX) {
            set_error(ctx, GL_STACK_OVERFLOW);
            return;
        }
        copy_mat(ctx->mv_stack[ctx->mv_top + 1u], ctx->mv_stack[ctx->mv_top]);
        ctx->mv_top++;
    }
}

void APIENTRY glPopMatrix(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_op0(G9DL_POP_MATRIX);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (ctx->matrix_mode == GL_PROJECTION) {
        if (ctx->proj_top == 0u) { set_error(ctx, GL_STACK_UNDERFLOW); return; }
        ctx->proj_top--;
    } else if (ctx->matrix_mode == GL_TEXTURE) {
        if (ctx->tex_top == 0u) { set_error(ctx, GL_STACK_UNDERFLOW); return; }
        ctx->tex_top--;
    } else {
        if (ctx->mv_top == 0u) { set_error(ctx, GL_STACK_UNDERFLOW); return; }
        ctx->mv_top--;
    }
    mark_matrix_dirty(ctx);
}

void APIENTRY glTranslatef(GLfloat x, GLfloat y, GLfloat z) {
    float t[16];
    G9GlContext *ctx = active_ctx();
    float *cur;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f3(G9DL_TRANSLATEF, x, y, z);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    identity_mat(t);
    t[12] = x; t[13] = y; t[14] = z;
    cur = current_matrix(ctx);
    mul_mat(cur, cur, t);
    mark_matrix_dirty(ctx);
}

void APIENTRY glTranslated(GLdouble x, GLdouble y, GLdouble z) {
    glTranslatef((GLfloat)x, (GLfloat)y, (GLfloat)z);
}

void APIENTRY glScalef(GLfloat x, GLfloat y, GLfloat z) {
    float s[16];
    G9GlContext *ctx = active_ctx();
    float *cur;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f3(G9DL_SCALEF, x, y, z);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    identity_mat(s);
    s[0] = x; s[5] = y; s[10] = z;
    cur = current_matrix(ctx);
    mul_mat(cur, cur, s);
    mark_matrix_dirty(ctx);
}

void APIENTRY glScaled(GLdouble x, GLdouble y, GLdouble z) {
    glScalef((GLfloat)x, (GLfloat)y, (GLfloat)z);
}

void APIENTRY glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z) {
    float r[16];
    float len, inv_len, nx, ny, nz, s, c, omc;
    G9GlContext *ctx = active_ctx();
    float *cur;

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f4(G9DL_ROTATEF, angle, x, y, z);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    len = g9_sqrtf(x * x + y * y + z * z);
    if (!(len > 1.0e-30f))
        return;
    inv_len = 1.0f / len;
    nx = x * inv_len; ny = y * inv_len; nz = z * inv_len;

    g9_sincos_deg((double)angle, &s, &c);
    omc = 1.0f - c;

    identity_mat(r);
    r[0]  = nx * nx * omc + c;
    r[1]  = ny * nx * omc + nz * s;
    r[2]  = nx * nz * omc - ny * s;
    r[4]  = nx * ny * omc - nz * s;
    r[5]  = ny * ny * omc + c;
    r[6]  = ny * nz * omc + nx * s;
    r[8]  = nx * nz * omc + ny * s;
    r[9]  = ny * nz * omc - nx * s;
    r[10] = nz * nz * omc + c;

    cur = current_matrix(ctx);
    mul_mat(cur, cur, r);
    mark_matrix_dirty(ctx);
}

void APIENTRY glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z) {
    glRotatef((GLfloat)angle, (GLfloat)x, (GLfloat)y, (GLfloat)z);
}

void APIENTRY glOrtho(GLdouble left, GLdouble right, GLdouble bottom,
                      GLdouble top, GLdouble zNear, GLdouble zFar) {
    float m[16];
    double rl, tb, fn;
    G9GlContext *ctx = active_ctx();
    float *cur;

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f6(G9DL_ORTHO, (float)left, (float)right, (float)bottom,
                     (float)top, (float)zNear, (float)zFar);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (left == right || bottom == top || zNear == zFar) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    rl = right - left; tb = top - bottom; fn = zFar - zNear;

    identity_mat(m);
    m[0]  = (float)(2.0 / rl);
    m[5]  = (float)(2.0 / tb);
    m[10] = (float)(-2.0 / fn);
    m[12] = (float)(-(right + left) / rl);
    m[13] = (float)(-(top + bottom) / tb);
    m[14] = (float)(-(zFar + zNear) / fn);

    cur = current_matrix(ctx);
    mul_mat(cur, cur, m);
    mark_matrix_dirty(ctx);
}

void APIENTRY glFrustum(GLdouble left, GLdouble right, GLdouble bottom,
                        GLdouble top, GLdouble zNear, GLdouble zFar) {
    float m[16];
    double rl, tb, fn;
    unsigned i;
    G9GlContext *ctx = active_ctx();
    float *cur;

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f6(G9DL_FRUSTUM, (float)left, (float)right, (float)bottom,
                     (float)top, (float)zNear, (float)zFar);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (zNear <= 0.0 || zFar <= 0.0 || left == right || bottom == top || zNear == zFar) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    rl = right - left; tb = top - bottom; fn = zFar - zNear;

    for (i = 0u; i < 16u; i++) m[i] = 0.0f;
    m[0]  = (float)((2.0 * zNear) / rl);
    m[5]  = (float)((2.0 * zNear) / tb);
    m[8]  = (float)((right + left) / rl);
    m[9]  = (float)((top + bottom) / tb);
    m[10] = (float)(-(zFar + zNear) / fn);
    m[11] = -1.0f;
    m[14] = (float)((-2.0 * zFar * zNear) / fn);

    cur = current_matrix(ctx);
    mul_mat(cur, cur, m);
    mark_matrix_dirty(ctx);
}

/* ---- User Clip Planes (GL_CLIP_PLANE0..5) ---- */

void APIENTRY glClipPlane(GLenum plane, const GLdouble *equation) {
    G9GlContext *ctx = active_ctx();
    double invm[16];
    unsigned idx, j;

    if (!ctx) return;
    if (dlist_compiling()) {
        if (equation) dlist_rec_clip_plane(plane, equation);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (plane < GL_CLIP_PLANE0 || plane > GL_CLIP_PLANE5) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!equation) { set_error(ctx, GL_INVALID_VALUE); return; }

    idx = (unsigned)(plane - GL_CLIP_PLANE0);
    if (invert_mat4_double(invm, ctx->mv_stack[ctx->mv_top])) {
        for (j = 0u; j < 4u; j++) {
            ctx->clip_planes[idx][j] =
                equation[0] * invm[j * 4u + 0u] +
                equation[1] * invm[j * 4u + 1u] +
                equation[2] * invm[j * 4u + 2u] +
                equation[3] * invm[j * 4u + 3u];
        }
    } else {
        for (j = 0u; j < 4u; j++)
            ctx->clip_planes[idx][j] = equation[j];
    }
}

void APIENTRY glGetClipPlane(GLenum plane, GLdouble *equation) {
    G9GlContext *ctx = active_ctx();
    unsigned idx, j;
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (plane < GL_CLIP_PLANE0 || plane > GL_CLIP_PLANE5) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!equation) { set_error(ctx, GL_INVALID_VALUE); return; }
    idx = (unsigned)(plane - GL_CLIP_PLANE0);
    for (j = 0u; j < 4u; j++)
        equation[j] = ctx->clip_planes[idx][j];
}

/* ---- State enable/disable, culling, polygon mode/offset, shading, hints ---- */

static int set_core_cap(G9GlContext *ctx, GLenum cap, int on) {
    if (cap == GL_CULL_FACE) { ctx->cull_enabled = on; return 1; }
    if (cap == GL_SCISSOR_TEST) { ctx->scissor_enabled = on; return 1; }
    if (cap == GL_DEPTH_TEST) { ctx->depth_test_enabled = on; return 1; }
    if (cap == GL_BLEND) { ctx->blend_enabled = on; return 1; }
    if (cap == GL_TEXTURE_1D) { ctx->tex1d_enabled = on; return 1; }
    if (cap == GL_TEXTURE_2D) { ctx->tex2d_enabled = on; return 1; }
    if (cap == GL_ALPHA_TEST) { ctx->alpha_test = on; return 1; }
    if (cap == GL_DITHER) { ctx->dither_enabled = on; return 1; }
    if (cap == GL_COLOR_LOGIC_OP) { ctx->color_logic_op = on; return 1; }
    if (cap == GL_INDEX_LOGIC_OP) { ctx->index_logic_op = on; return 1; }
    if (cap == GL_POLYGON_OFFSET_FILL) { ctx->poly_offset_fill = on; return 1; }
    if (cap == GL_POLYGON_OFFSET_LINE) { ctx->poly_offset_line = on; return 1; }
    if (cap == GL_POLYGON_OFFSET_POINT) { ctx->poly_offset_point = on; return 1; }
    if (cap >= GL_CLIP_PLANE0 && cap <= GL_CLIP_PLANE5) {
        unsigned bit = 1u << (unsigned)(cap - GL_CLIP_PLANE0);
        if (on) ctx->clip_plane_mask |= bit;
        else ctx->clip_plane_mask &= ~bit;
        return 1;
    }
    if (cap >= GL_TEXTURE_GEN_S && cap <= GL_TEXTURE_GEN_Q) {
        ctx->texgen[cap - GL_TEXTURE_GEN_S].enabled = on;
        ctx->texgen_any = ctx->texgen[0].enabled || ctx->texgen[1].enabled ||
                          ctx->texgen[2].enabled || ctx->texgen[3].enabled;
        return 1;
    }
    return 0;
}

void APIENTRY glEnable(GLenum cap) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_ENABLE, cap);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (set_core_cap(ctx, cap, 1) || light_enable(cap, 1) ||
        game_enable(cap, 1) || eval_enable(cap, 1))
        return;
    if (is_known_unsupported_cap(cap))
        set_error(ctx, GL_INVALID_OPERATION);
    else
        set_error(ctx, GL_INVALID_ENUM);
}

void APIENTRY glDisable(GLenum cap) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_DISABLE, cap);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (set_core_cap(ctx, cap, 0) || light_enable(cap, 0) ||
        game_enable(cap, 0) || eval_enable(cap, 0))
        return;
    if (is_known_unsupported_cap(cap))
        return;
    set_error(ctx, GL_INVALID_ENUM);
}

GLboolean APIENTRY glIsEnabled(GLenum cap) {
    G9GlContext *ctx = active_ctx();
    GLboolean arr_en = GL_FALSE;
    int enabled = 0;
    if (!ctx) return GL_FALSE;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return GL_FALSE; }
    if (cap == GL_CULL_FACE) return ctx->cull_enabled ? GL_TRUE : GL_FALSE;
    if (cap == GL_SCISSOR_TEST) return ctx->scissor_enabled ? GL_TRUE : GL_FALSE;
    if (cap == GL_DEPTH_TEST) return ctx->depth_test_enabled ? GL_TRUE : GL_FALSE;
    if (cap == GL_BLEND) return ctx->blend_enabled ? GL_TRUE : GL_FALSE;
    if (cap == GL_TEXTURE_1D) return ctx->tex1d_enabled ? GL_TRUE : GL_FALSE;
    if (cap == GL_TEXTURE_2D) return ctx->tex2d_enabled ? GL_TRUE : GL_FALSE;
    if (cap == GL_ALPHA_TEST) return ctx->alpha_test ? GL_TRUE : GL_FALSE;
    if (cap == GL_DITHER) return ctx->dither_enabled ? GL_TRUE : GL_FALSE;
    if (cap == GL_COLOR_LOGIC_OP) return ctx->color_logic_op ? GL_TRUE : GL_FALSE;
    if (cap == GL_INDEX_LOGIC_OP) return ctx->index_logic_op ? GL_TRUE : GL_FALSE;
    if (cap == GL_POLYGON_OFFSET_FILL) return ctx->poly_offset_fill ? GL_TRUE : GL_FALSE;
    if (cap == GL_POLYGON_OFFSET_LINE) return ctx->poly_offset_line ? GL_TRUE : GL_FALSE;
    if (cap == GL_POLYGON_OFFSET_POINT) return ctx->poly_offset_point ? GL_TRUE : GL_FALSE;
    if (cap >= GL_CLIP_PLANE0 && cap <= GL_CLIP_PLANE5)
        return (ctx->clip_plane_mask & (1u << (unsigned)(cap - GL_CLIP_PLANE0))) ? GL_TRUE : GL_FALSE;
    if (cap >= GL_TEXTURE_GEN_S && cap <= GL_TEXTURE_GEN_Q)
        return ctx->texgen[cap - GL_TEXTURE_GEN_S].enabled ? GL_TRUE : GL_FALSE;
    if (light_is_enabled(cap, &arr_en)) return arr_en;
    if (game_is_enabled(cap, &enabled)) return enabled ? GL_TRUE : GL_FALSE;
    if (eval_is_enabled(cap, &arr_en)) return arr_en;
    if (g9gl_arrays_is_enabled(ctx, cap, &arr_en)) return arr_en;
    if (is_known_unsupported_cap(cap)) return GL_FALSE;
    set_error(ctx, GL_INVALID_ENUM);
    return GL_FALSE;
}

void APIENTRY glCullFace(GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_CULL_FACE, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (mode == GL_FRONT || mode == GL_BACK || mode == GL_FRONT_AND_BACK)
        ctx->cull_mode = mode;
    else
        set_error(ctx, GL_INVALID_ENUM);
}

void APIENTRY glFrontFace(GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_FRONT_FACE, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (mode == GL_CCW || mode == GL_CW)
        ctx->front_face = mode;
    else
        set_error(ctx, GL_INVALID_ENUM);
}

void APIENTRY glShadeModel(GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_SHADE_MODEL, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (mode == GL_SMOOTH || mode == GL_FLAT)
        ctx->shade_model = mode;
    else
        set_error(ctx, GL_INVALID_ENUM);
}

void APIENTRY glPolygonMode(GLenum face, GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u2(G9DL_POLYGON_MODE, face, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (mode != GL_POINT && mode != GL_LINE && mode != GL_FILL) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (face == GL_FRONT || face == GL_FRONT_AND_BACK)
        ctx->poly_mode_front = mode;
    if (face == GL_BACK || face == GL_FRONT_AND_BACK)
        ctx->poly_mode_back = mode;
}

void APIENTRY glPolygonOffset(GLfloat factor, GLfloat units) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f2(G9DL_POLYGON_OFFSET, factor, units);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->poly_offset_factor = factor;
    ctx->poly_offset_units = units;
}

void APIENTRY glHint(GLenum target, GLenum mode) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u2(G9DL_HINT, target, mode);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (mode != GL_DONT_CARE && mode != GL_FASTEST && mode != GL_NICEST) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    switch (target) {
    case GL_PERSPECTIVE_CORRECTION_HINT: ctx->hints[0] = mode; break;
    case GL_POINT_SMOOTH_HINT:           ctx->hints[1] = mode; break;
    case GL_LINE_SMOOTH_HINT:            ctx->hints[2] = mode; break;
    case GL_POLYGON_SMOOTH_HINT:         ctx->hints[3] = mode; break;
    case GL_FOG_HINT:                    ctx->hints[4] = mode; break;
    default: set_error(ctx, GL_INVALID_ENUM); break;
    }
}

/* ---- State queries (glGetBooleanv / Integerv / Floatv / Doublev) ---- */

static int game_query(const G9GlContext *ctx, GLenum pname, GLfloat *v) {
    int count;
    switch (pname) {
    case GL_LINE_WIDTH: v[0] = ctx->line_width; return 1;
    case GL_POINT_SIZE: v[0] = ctx->point_size; return 1;
    case GL_LINE_WIDTH_RANGE:
    case GL_POINT_SIZE_RANGE: v[0] = 1.0f; v[1] = 8.0f; return 2;
    case GL_LINE_WIDTH_GRANULARITY:
    case GL_POINT_SIZE_GRANULARITY: v[0] = 1.0f; return 1;
    case GL_ALPHA_TEST: v[0] = (GLfloat)ctx->alpha_test; return 1;
    case GL_ALPHA_TEST_FUNC: v[0] = (GLfloat)ctx->alpha_func; return 1;
    case GL_ALPHA_TEST_REF: v[0] = ctx->alpha_ref; return 1;
    case GL_DRAW_BUFFER: v[0] = (GLfloat)ctx->draw_buffer; return 1;
    case GL_READ_BUFFER: v[0] = (GLfloat)ctx->read_buffer; return 1;
    default: break;
    }
    count = game_get(pname, v);
    if (count) return count;
    count = light_get(pname, v);
    if (count) return count;
    count = px_get(ctx, pname, v);
    if (count) return count;
    count = sf_get(pname, v);
    if (count) return count;
    count = eval_get(pname, v);
    if (count) return count;
    return dlist_get(pname, v);
}

static unsigned get_state(GLenum pname, GLdouble *params, const void *output) {
    G9GlContext *ctx = active_ctx();
    GLfloat values[4];
    GLint integer;
    if (!ctx) return 0u;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return 0u; }
    if (!output) { set_error(ctx, GL_INVALID_VALUE); return 0u; }

    if (pname >= GL_CLIP_PLANE0 && pname <= GL_CLIP_PLANE5) {
        params[0] = (ctx->clip_plane_mask & (1u << (unsigned)(pname - GL_CLIP_PLANE0))) ? 1 : 0;
        return 1u;
    }
    if (pname >= GL_TEXTURE_GEN_S && pname <= GL_TEXTURE_GEN_Q) {
        params[0] = ctx->texgen[pname - GL_TEXTURE_GEN_S].enabled ? 1 : 0;
        return 1u;
    }

    switch (pname) {
    case GL_VIEWPORT:
        params[0] = ctx->vp_x; params[1] = ctx->vp_y;
        params[2] = ctx->vp_w; params[3] = ctx->vp_h;
        return 4u;
    case GL_SCISSOR_BOX:
        params[0] = ctx->sc_x; params[1] = ctx->sc_y;
        params[2] = ctx->sc_w; params[3] = ctx->sc_h;
        return 4u;
    case GL_SCISSOR_TEST:    params[0] = ctx->scissor_enabled ? 1 : 0; break;
    case GL_CULL_FACE:       params[0] = ctx->cull_enabled ? 1 : 0; break;
    case GL_CULL_FACE_MODE:  params[0] = (GLint)ctx->cull_mode; break;
    case GL_FRONT_FACE:      params[0] = (GLint)ctx->front_face; break;
    case GL_SHADE_MODEL:     params[0] = (GLint)ctx->shade_model; break;
    case GL_POLYGON_MODE:
        params[0] = (GLint)ctx->poly_mode_front;
        params[1] = (GLint)ctx->poly_mode_back;
        return 2u;
    case GL_POLYGON_OFFSET_FACTOR: params[0] = ctx->poly_offset_factor; break;
    case GL_POLYGON_OFFSET_UNITS:  params[0] = ctx->poly_offset_units; break;
    case GL_POLYGON_OFFSET_FILL:   params[0] = ctx->poly_offset_fill ? 1 : 0; break;
    case GL_POLYGON_OFFSET_LINE:   params[0] = ctx->poly_offset_line ? 1 : 0; break;
    case GL_POLYGON_OFFSET_POINT:  params[0] = ctx->poly_offset_point ? 1 : 0; break;
    case GL_MATRIX_MODE:              params[0] = (GLint)ctx->matrix_mode; break;
    case GL_MODELVIEW_STACK_DEPTH:    params[0] = (GLint)(ctx->mv_top + 1u); break;
    case GL_PROJECTION_STACK_DEPTH:   params[0] = (GLint)(ctx->proj_top + 1u); break;
    case GL_TEXTURE_STACK_DEPTH:      params[0] = (GLint)(ctx->tex_top + 1u); break;
    case GL_MAX_MODELVIEW_STACK_DEPTH:  params[0] = (GLint)G9GL_MV_STACK_MAX; break;
    case GL_MAX_PROJECTION_STACK_DEPTH: params[0] = (GLint)G9GL_PROJ_STACK_MAX; break;
    case GL_MAX_TEXTURE_STACK_DEPTH:    params[0] = (GLint)G9GL_TEX_STACK_MAX; break;
    case GL_MAX_CLIP_PLANES:            params[0] = 6; break;
    case GL_MAX_VIEWPORT_DIMS:
        params[0] = (GLint)G9GL_MAX_W;
        params[1] = (GLint)G9GL_MAX_H;
        return 2u;
    case GL_MAX_TEXTURE_SIZE: params[0] = (GLint)G9GL_MAX_TEX_SIZE; break;
    case GL_PACK_ALIGNMENT:   params[0] = ctx->pack.alignment; break;
    case GL_UNPACK_ALIGNMENT: params[0] = ctx->unpack.alignment; break;
    case GL_RED_BITS:
    case GL_GREEN_BITS:
    case GL_BLUE_BITS:        params[0] = 8; break;
    case GL_ALPHA_BITS:
    case GL_STENCIL_BITS:
    case GL_INDEX_BITS:
    case GL_ACCUM_RED_BITS:
    case GL_ACCUM_GREEN_BITS:
    case GL_ACCUM_BLUE_BITS:
    case GL_ACCUM_ALPHA_BITS:
    case GL_AUX_BUFFERS:
    case GL_STEREO:
    case GL_INDEX_MODE:
    case GL_STENCIL_TEST:
    case GL_POINT_SMOOTH:
    case GL_LINE_SMOOTH:
    case GL_POLYGON_SMOOTH:   params[0] = 0; break;
    case GL_SUBPIXEL_BITS:    params[0] = 4; break;
    case GL_DEPTH_BITS:       params[0] = 16; break;
    case GL_DOUBLEBUFFER:     params[0] = ctx->double_buffer ? 1 : 0; break;
    case GL_RGBA_MODE:        params[0] = 1; break;
    case GL_DITHER:           params[0] = ctx->dither_enabled ? 1 : 0; break;
    case GL_COLOR_LOGIC_OP:   params[0] = ctx->color_logic_op ? 1 : 0; break;
    case GL_INDEX_LOGIC_OP:   params[0] = ctx->index_logic_op ? 1 : 0; break;
    case GL_LOGIC_OP_MODE:    params[0] = (GLint)ctx->logic_op_mode; break;
    case GL_COLOR_WRITEMASK:
        params[0] = ctx->color_mask[0]; params[1] = ctx->color_mask[1];
        params[2] = ctx->color_mask[2]; params[3] = ctx->color_mask[3];
        return 4u;
    case GL_INDEX_CLEAR_VALUE: params[0] = ctx->clear_index; break;
    case GL_INDEX_WRITEMASK:   params[0] = (GLdouble)(GLint)ctx->index_mask; break;
    case GL_ACCUM_CLEAR_VALUE:
        for (unsigned i = 0u; i < 4u; i++) params[i] = ctx->accum_clear[i];
        return 4u;
    case GL_STENCIL_CLEAR_VALUE:      params[0] = ctx->stencil_clear; break;
    case GL_STENCIL_FUNC:             params[0] = (GLint)ctx->stencil_func; break;
    case GL_STENCIL_REF:              params[0] = ctx->stencil_ref; break;
    case GL_STENCIL_VALUE_MASK:       params[0] = (GLdouble)(GLint)ctx->stencil_value_mask; break;
    case GL_STENCIL_WRITEMASK:        params[0] = (GLdouble)(GLint)ctx->stencil_write_mask; break;
    case GL_STENCIL_FAIL:             params[0] = (GLint)ctx->stencil_fail; break;
    case GL_STENCIL_PASS_DEPTH_FAIL:  params[0] = (GLint)ctx->stencil_zfail; break;
    case GL_STENCIL_PASS_DEPTH_PASS:  params[0] = (GLint)ctx->stencil_zpass; break;
    case GL_PERSPECTIVE_CORRECTION_HINT: params[0] = (GLint)ctx->hints[0]; break;
    case GL_POINT_SMOOTH_HINT:           params[0] = (GLint)ctx->hints[1]; break;
    case GL_LINE_SMOOTH_HINT:            params[0] = (GLint)ctx->hints[2]; break;
    case GL_POLYGON_SMOOTH_HINT:         params[0] = (GLint)ctx->hints[3]; break;
    case GL_FOG_HINT:                    params[0] = (GLint)ctx->hints[4]; break;
    case GL_DEPTH_TEST:       params[0] = ctx->depth_test_enabled ? 1 : 0; break;
    case GL_DEPTH_WRITEMASK:  params[0] = ctx->depth_mask ? 1 : 0; break;
    case GL_DEPTH_FUNC:       params[0] = (GLint)ctx->depth_func; break;
    case GL_BLEND:            params[0] = ctx->blend_enabled ? 1 : 0; break;
    case GL_BLEND_SRC:        params[0] = (GLint)ctx->blend_src; break;
    case GL_BLEND_DST:        params[0] = (GLint)ctx->blend_dst; break;
    case GL_TEXTURE_1D:       params[0] = ctx->tex1d_enabled ? 1 : 0; break;
    case GL_TEXTURE_2D:       params[0] = ctx->tex2d_enabled ? 1 : 0; break;
    case GL_TEXTURE_BINDING_1D: params[0] = (GLint)bound_tex_1d(ctx)->name; break;
    case GL_TEXTURE_BINDING_2D: params[0] = (GLint)bound_tex(ctx)->name; break;
    case GL_MODELVIEW_MATRIX:
    case GL_PROJECTION_MATRIX:
    case GL_TEXTURE_MATRIX: {
        const float *m = (pname == GL_MODELVIEW_MATRIX)
                             ? ctx->mv_stack[ctx->mv_top]
                             : ((pname == GL_PROJECTION_MATRIX)
                                    ? ctx->proj_stack[ctx->proj_top]
                                    : ctx->tex_stack[ctx->tex_top]);
        for (unsigned i = 0u; i < 16u; ++i) params[i] = m[i];
        return 16u;
    }
    case GL_CURRENT_COLOR:
    case GL_COLOR_CLEAR_VALUE:
    case GL_CURRENT_TEXTURE_COORDS: {
        const float *v = pname == GL_CURRENT_COLOR ? ctx->cur_color :
            (pname == GL_COLOR_CLEAR_VALUE ? ctx->clear_rgba : ctx->cur_texcoord);
        for (unsigned i = 0u; i < 4u; ++i) params[i] = v[i];
        return 4u;
    }
    case GL_DEPTH_CLEAR_VALUE: params[0] = ctx->clear_depth; break;
    case GL_DEPTH_RANGE:
        params[0] = ctx->depth_near;
        params[1] = ctx->depth_far;
        return 2u;
    case GL_CURRENT_NORMAL:
        for (unsigned i = 0u; i < 3u; ++i) params[i] = ctx->cur_normal[i];
        return 3u;
    case GL_CURRENT_INDEX: params[0] = ctx->cur_index; break;
    case GL_MAX_CLIENT_ATTRIB_STACK_DEPTH: params[0] = G9GL_CLIENT_DEPTH; break;
    case GL_CLIENT_ATTRIB_STACK_DEPTH:     params[0] = ctx->client_depth; break;
    default: {
        if (g9gl_arrays_get_scalar_int(ctx, pname, &integer)) {
            params[0] = integer;
            break;
        }
        int n = game_query(ctx, pname, values);
        if (n <= 0) { set_error(ctx, GL_INVALID_ENUM); return 0u; }
        for (int k = 0; k < n; ++k) params[k] = values[k];
        return (unsigned)n;
    }
    }
    return 1u;
}

void APIENTRY glGetDoublev(GLenum name, GLdouble *out) {
    (void)get_state(name, out, out);
}

void APIENTRY glGetFloatv(GLenum name, GLfloat *out) {
    GLdouble v[16];
    unsigned count = get_state(name, v, out);
    for (unsigned i = 0u; i < count; ++i) out[i] = (GLfloat)v[i];
}

void APIENTRY glGetBooleanv(GLenum name, GLboolean *out) {
    GLdouble v[16];
    unsigned count = get_state(name, v, out);
    for (unsigned i = 0u; i < count; ++i) out[i] = v[i] != 0.0 ? GL_TRUE : GL_FALSE;
}

void APIENTRY glGetIntegerv(GLenum name, GLint *out) {
    GLdouble v[16];
    unsigned count = get_state(name, v, out);
    for (unsigned i = 0u; i < count; ++i) {
        switch (name) {
        case GL_CURRENT_COLOR: case GL_CURRENT_NORMAL: case GL_COLOR_CLEAR_VALUE:
        case GL_DEPTH_CLEAR_VALUE: case GL_DEPTH_RANGE: case GL_ALPHA_TEST_REF:
        case GL_CURRENT_RASTER_COLOR: case GL_FOG_COLOR: case GL_LIGHT_MODEL_AMBIENT:
        case GL_ACCUM_CLEAR_VALUE:
            out[i] = g9gl_arr_normf_to_glint((float)v[i]);
            break;
        default:
            if (v[i] >= 2147483647.0) out[i] = 2147483647;
            else if (v[i] <= -2147483648.0) out[i] = -2147483647 - 1;
            else if (v[i] != v[i]) out[i] = 0;
            else out[i] = (GLint)(v[i] < 0.0 ? v[i] - 0.5 : v[i] + 0.5);
        }
    }
}

void APIENTRY glPushClientAttrib(GLbitfield mask) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (ctx->client_depth == G9GL_CLIENT_DEPTH) { set_error(ctx, GL_STACK_OVERFLOW); return; }
    G9ClientSlot *slot = &ctx->client_stack[ctx->client_depth++];
    slot->mask = mask;
    if (mask & GL_CLIENT_VERTEX_ARRAY_BIT) slot->arrays = ctx->arrays;
    if (mask & GL_CLIENT_PIXEL_STORE_BIT) {
        slot->pack = ctx->pack;
        slot->unpack = ctx->unpack;
    }
}

void APIENTRY glPopClientAttrib(void) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!ctx->client_depth) { set_error(ctx, GL_STACK_UNDERFLOW); return; }
    G9ClientSlot *slot = &ctx->client_stack[--ctx->client_depth];
    if (slot->mask & GL_CLIENT_VERTEX_ARRAY_BIT) ctx->arrays = slot->arrays;
    if (slot->mask & GL_CLIENT_PIXEL_STORE_BIT) {
        ctx->pack = slot->pack;
        ctx->unpack = slot->unpack;
    }
}

/* ---- Fixed-function 1D & 2D textures, TexGen, depth, alpha, and blending ---- */

static int parse_tex_internal_format(GLint internalformat, int *out_mode) {
    switch (internalformat) {
    case 4:
    case GL_RGBA: case GL_RGBA2: case GL_RGBA4: case GL_RGB5_A1:
    case GL_RGBA8: case GL_RGBA12: case GL_RGBA16:
        *out_mode = G9GL_TEX_FMT_RGBA;
        return 1;
    case 3:
    case GL_RGB: case GL_RGB4: case GL_RGB5: case GL_RGB8:
    case GL_RGB10: case GL_RGB12: case GL_RGB16:
#ifdef GL_R3_G3_B2
    case GL_R3_G3_B2:
#endif
        *out_mode = G9GL_TEX_FMT_RGB;
        return 1;
    case 1:
    case GL_LUMINANCE: case GL_LUMINANCE4: case GL_LUMINANCE8:
    case GL_LUMINANCE12: case GL_LUMINANCE16:
        *out_mode = G9GL_TEX_FMT_LUMINANCE;
        return 1;
    case 2:
    case GL_LUMINANCE_ALPHA: case GL_LUMINANCE4_ALPHA4: case GL_LUMINANCE6_ALPHA2:
    case GL_LUMINANCE8_ALPHA8: case GL_LUMINANCE12_ALPHA4:
    case GL_LUMINANCE12_ALPHA12: case GL_LUMINANCE16_ALPHA16:
        *out_mode = G9GL_TEX_FMT_LUMINANCE_ALPHA;
        return 1;
    case GL_ALPHA: case GL_ALPHA4: case GL_ALPHA8:
    case GL_ALPHA12: case GL_ALPHA16:
        *out_mode = G9GL_TEX_FMT_ALPHA;
        return 1;
    case GL_INTENSITY: case GL_INTENSITY4: case GL_INTENSITY8:
    case GL_INTENSITY12: case GL_INTENSITY16:
        *out_mode = G9GL_TEX_FMT_INTENSITY;
        return 1;
    default:
        return 0;
    }
}

void APIENTRY glGenTextures(GLsizei n, GLuint *textures) {
    G9GlContext *ctx = active_ctx();
    unsigned free_slots = 0u, i;
    GLsizei k;

    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (n < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (n == 0) return;
    if (!textures) { set_error(ctx, GL_INVALID_VALUE); return; }

    for (i = 1u; i < G9GL_MAX_TEXTURES; i++) {
        if (!ctx->textures[i].used)
            free_slots++;
    }
    if ((unsigned)n > free_slots) {
        for (k = 0; k < n; k++) textures[k] = 0u;
        set_error(ctx, GL_OUT_OF_MEMORY);
        return;
    }

    for (k = 0; k < n; k++) {
        GLuint id = ctx->next_tex_name;
        if (id == 0u) id = 1u;
        while (find_tex_slot(ctx, id) >= 0) {
            id++;
            if (id == 0u) id = 1u;
        }
        ctx->next_tex_name = id + 1u;
        if (ctx->next_tex_name == 0u) ctx->next_tex_name = 1u;
        (void)alloc_tex_slot(ctx, id);
        textures[k] = id;
    }
}

void APIENTRY glBindTexture(GLenum target, GLuint texture) {
    G9GlContext *ctx = active_ctx();
    int slot;

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u2(G9DL_BIND_TEXTURE, target, texture);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }

    if (texture == 0u) {
        if (target == GL_TEXTURE_1D) ctx->bound_tex1d_slot = 0u;
        else ctx->bound_tex_slot = 0u;
        return;
    }

    slot = find_tex_slot(ctx, texture);
    if (slot < 0) {
        slot = alloc_tex_slot(ctx, texture);
        if (slot < 0) { set_error(ctx, GL_OUT_OF_MEMORY); return; }
    } else if (ctx->textures[slot].instantiated &&
               ctx->textures[slot].target_bound != 0u &&
               ctx->textures[slot].target_bound != target) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    ctx->textures[slot].instantiated = 1;
    ctx->textures[slot].target_bound = target;
    if (target == GL_TEXTURE_1D) ctx->bound_tex1d_slot = (unsigned)slot;
    else ctx->bound_tex_slot = (unsigned)slot;
}

void APIENTRY glDeleteTextures(GLsizei n, const GLuint *textures) {
    G9GlContext *ctx = active_ctx();
    GLsizei k;

    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (n < 0) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (n == 0) return;
    if (!textures) { set_error(ctx, GL_INVALID_VALUE); return; }

    for (k = 0; k < n; k++) {
        GLuint id = textures[k];
        int slot;
        if (id == 0u) continue;
        slot = find_tex_slot(ctx, id);
        if (slot <= 0) continue;
        if (ctx->gpu_tex_valid && ctx->gpu_tex_name == id)
            ctx->gpu_tex_valid = 0;
        free_tex_pixels(&ctx->textures[slot]);
        zero_bytes(&ctx->textures[slot], (unsigned)sizeof(ctx->textures[slot]));
        if (ctx->bound_tex_slot == (unsigned)slot)
            ctx->bound_tex_slot = 0u;
        if (ctx->bound_tex1d_slot == (unsigned)slot)
            ctx->bound_tex1d_slot = 0u;
    }
}

GLboolean APIENTRY glIsTexture(GLuint texture) {
    G9GlContext *ctx = active_ctx();
    int slot;
    if (!ctx) return GL_FALSE;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return GL_FALSE; }
    if (texture == 0u) return GL_FALSE;
    slot = find_tex_slot(ctx, texture);
    return (slot > 0 && ctx->textures[slot].instantiated) ? GL_TRUE : GL_FALSE;
}

void APIENTRY glTexImage2D(GLenum target, GLint level, GLint internalformat,
                           GLsizei width, GLsizei height, GLint border,
                           GLenum format, GLenum type, const GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling() && target == GL_TEXTURE_2D) {
        dlist_rec_tex_image(0, level, internalformat, width, height, border, format, type, pixels);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_2D && target != GL_PROXY_TEXTURE_2D) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    px_tex_image_common(ctx, 0, target == GL_PROXY_TEXTURE_2D, level, internalformat,
                        width, height, border, format, type, pixels);
}

void APIENTRY glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                              GLsizei width, GLsizei height, GLenum format,
                              GLenum type, const GLvoid *pixels) {
    G9GlContext *ctx = active_ctx();
    G9GlTexObj *tex;
    G9GlLevel *image;
    unsigned comps = 0u, tbytes = 0u;

    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_tex_subimage(0, level, xoffset, yoffset, width, height, format, type, pixels);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_2D) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (level < 0 || level >= G9GL_LEVELS) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (!px_validate_format_type(ctx, format, type, 1, &comps, &tbytes)) return;

    tex = bound_tex(ctx);
    image = &tex->image[level];
    if (!image->argb || image->width == 0u || image->height == 0u) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (xoffset < 0 || yoffset < 0 || width < 0 || height < 0 ||
        (unsigned)xoffset > image->width || (unsigned)yoffset > image->height ||
        (unsigned)width > image->width - (unsigned)xoffset ||
        (unsigned)height > image->height - (unsigned)yoffset) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (width == 0 || height == 0) return;
    if (!pixels) { set_error(ctx, GL_INVALID_VALUE); return; }

    px_unpack_rect_argb(image->argb, image->width, (unsigned)xoffset, (unsigned)yoffset,
                        (unsigned)width, (unsigned)height, image->internal_mode,
                        format, type, &ctx->unpack, pixels);
    tex->gen++;
    if (ctx->gpu_tex_valid && ctx->gpu_tex_name == tex->name && !ctx->gpu_tex_is_1d)
        ctx->gpu_tex_valid = 0;
}

static void tex_param_set_scalar(G9GlContext *ctx, GLenum target, GLenum pname,
                                 GLint iparam, float fparam) {
    G9GlTexObj *tex;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    tex = (target == GL_TEXTURE_1D) ? bound_tex_1d(ctx) : bound_tex(ctx);
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER:
        if (iparam == GL_NEAREST || iparam == GL_LINEAR ||
            iparam == GL_NEAREST_MIPMAP_NEAREST || iparam == GL_LINEAR_MIPMAP_NEAREST) {
            tex->min_filter = (GLenum)iparam;
        } else if (iparam == GL_NEAREST_MIPMAP_LINEAR ||
                   iparam == GL_LINEAR_MIPMAP_LINEAR) {
            if (g9_chain_supported())
                tex->min_filter = (GLenum)iparam;
            else
                set_error(ctx, GL_INVALID_OPERATION);
        } else {
            set_error(ctx, GL_INVALID_ENUM);
        }
        break;
    case GL_TEXTURE_MAG_FILTER:
        if (iparam == GL_NEAREST || iparam == GL_LINEAR)
            tex->mag_filter = (GLenum)iparam;
        else
            set_error(ctx, GL_INVALID_ENUM);
        break;
    case GL_TEXTURE_WRAP_S:
        if (iparam == GL_REPEAT || iparam == GL_CLAMP || iparam == GL_CLAMP_TO_EDGE)
            tex->wrap_s = (GLenum)iparam;
        else
            set_error(ctx, GL_INVALID_ENUM);
        break;
    case GL_TEXTURE_WRAP_T:
        if (iparam == GL_REPEAT || iparam == GL_CLAMP || iparam == GL_CLAMP_TO_EDGE)
            tex->wrap_t = (GLenum)iparam;
        else
            set_error(ctx, GL_INVALID_ENUM);
        break;
    case GL_TEXTURE_PRIORITY:
        tex->priority = clamp01f(fparam);
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glTexParameteri(GLenum target, GLenum pname, GLint param) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u3(G9DL_TEX_PARAMI, target, pname, (GLuint)param);
        if (!dlist_exec_also()) return;
    }
    tex_param_set_scalar(ctx, target, pname, param, (float)param);
}

void APIENTRY glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
    G9GlContext *ctx = active_ctx();
    GLint iparam;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u2f1(G9DL_TEX_PARAMF, target, pname, param);
        if (!dlist_exec_also()) return;
    }
    iparam = (param >= 0.0f && param <= 1.0e9f) ? (GLint)(param + 0.5f) : -1;
    tex_param_set_scalar(ctx, target, pname, iparam, param);
}

void APIENTRY glTexParameteriv(GLenum target, GLenum pname, const GLint *params) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (pname == GL_TEXTURE_BORDER_COLOR) {
        G9GlTexObj *tex;
        float fv[4];
        if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
        fv[0] = norm_i32(params[0]); fv[1] = norm_i32(params[1]);
        fv[2] = norm_i32(params[2]); fv[3] = norm_i32(params[3]);
        if (dlist_compiling()) {
            dlist_rec_u2f4(G9DL_TEX_PARAMFV, target, pname, fv);
            if (!dlist_exec_also()) return;
        }
        if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
        if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D) {
            set_error(ctx, GL_INVALID_ENUM);
            return;
        }
        tex = (target == GL_TEXTURE_1D) ? bound_tex_1d(ctx) : bound_tex(ctx);
        for (unsigned i = 0u; i < 4u; i++) tex->border_color[i] = clamp01f(fv[i]);
        return;
    }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_TEXTURE_PRIORITY) {
        glTexParameterf(target, pname, norm_i32(params[0]));
        return;
    }
    glTexParameteri(target, pname, params[0]);
}

void APIENTRY glTexParameterfv(GLenum target, GLenum pname, const GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (pname == GL_TEXTURE_BORDER_COLOR) {
        G9GlTexObj *tex;
        if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
        if (dlist_compiling()) {
            dlist_rec_u2f4(G9DL_TEX_PARAMFV, target, pname, params);
            if (!dlist_exec_also()) return;
        }
        if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
        if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D) {
            set_error(ctx, GL_INVALID_ENUM);
            return;
        }
        tex = (target == GL_TEXTURE_1D) ? bound_tex_1d(ctx) : bound_tex(ctx);
        for (unsigned i = 0u; i < 4u; i++) tex->border_color[i] = clamp01f(params[i]);
        return;
    }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    glTexParameterf(target, pname, params[0]);
}

void APIENTRY glGetTexLevelParameteriv(GLenum target, GLint level, GLenum pname, GLint *out) {
    G9GlContext *ctx = active_ctx();
    const G9GlLevel *image;
    int has_pixels;
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D &&
        target != GL_PROXY_TEXTURE_1D && target != GL_PROXY_TEXTURE_2D) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!out || level < 0 || level >= G9GL_LEVELS) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (target == GL_TEXTURE_2D) image = &bound_tex(ctx)->image[level];
    else if (target == GL_TEXTURE_1D) image = &bound_tex_1d(ctx)->image[level];
    else if (target == GL_PROXY_TEXTURE_2D) image = &ctx->proxy_2d[level];
    else image = &ctx->proxy_1d[level];

    has_pixels = (image->width > 0u && image->height > 0u) ? 1 : 0;
    switch (pname) {
    case GL_TEXTURE_WIDTH:  *out = (GLint)image->width; break;
    case GL_TEXTURE_HEIGHT: *out = (GLint)image->height; break;
    case GL_TEXTURE_BORDER: *out = 0; break;
    case GL_TEXTURE_INTERNAL_FORMAT: *out = image->internal_format; break;
    case GL_TEXTURE_RED_SIZE:
    case GL_TEXTURE_GREEN_SIZE:
    case GL_TEXTURE_BLUE_SIZE:
        *out = has_pixels && (image->internal_mode == G9GL_TEX_FMT_RGB ||
                              image->internal_mode == G9GL_TEX_FMT_RGBA) ? 8 : 0;
        break;
    case GL_TEXTURE_ALPHA_SIZE:
        *out = has_pixels && (image->internal_mode == G9GL_TEX_FMT_RGBA ||
                              image->internal_mode == G9GL_TEX_FMT_ALPHA ||
                              image->internal_mode == G9GL_TEX_FMT_LUMINANCE_ALPHA) ? 8 : 0;
        break;
    case GL_TEXTURE_LUMINANCE_SIZE:
        *out = has_pixels && (image->internal_mode == G9GL_TEX_FMT_LUMINANCE ||
                              image->internal_mode == G9GL_TEX_FMT_LUMINANCE_ALPHA) ? 8 : 0;
        break;
    case GL_TEXTURE_INTENSITY_SIZE:
        *out = has_pixels && (image->internal_mode == G9GL_TEX_FMT_INTENSITY) ? 8 : 0;
        break;
    default: set_error(ctx, GL_INVALID_ENUM); break;
    }
}

void APIENTRY glGetTexParameterfv(GLenum target, GLenum pname, GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    const G9GlTexObj *tex;

    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_1D && target != GL_TEXTURE_2D) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    tex = (target == GL_TEXTURE_1D) ? bound_tex_1d(ctx) : bound_tex(ctx);
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER: params[0] = (GLfloat)tex->min_filter; break;
    case GL_TEXTURE_MAG_FILTER: params[0] = (GLfloat)tex->mag_filter; break;
    case GL_TEXTURE_WRAP_S:     params[0] = (GLfloat)tex->wrap_s; break;
    case GL_TEXTURE_WRAP_T:     params[0] = (GLfloat)tex->wrap_t; break;
    case GL_TEXTURE_PRIORITY:   params[0] = tex->priority; break;
    case GL_TEXTURE_RESIDENT:   params[0] = 1.0f; break;
    case GL_TEXTURE_BORDER_COLOR:
        params[0] = tex->border_color[0]; params[1] = tex->border_color[1];
        params[2] = tex->border_color[2]; params[3] = tex->border_color[3];
        break;
    default: set_error(ctx, GL_INVALID_ENUM); break;
    }
}

void APIENTRY glGetTexParameteriv(GLenum target, GLenum pname, GLint *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];
    GLenum prev_err;

    if (!ctx) return;
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    prev_err = ctx->error;
    glGetTexParameterfv(target, pname, fv);
    if (ctx->error != prev_err) return;
    if (pname == GL_TEXTURE_BORDER_COLOR) {
        for (unsigned i = 0u; i < 4u; i++)
            params[i] = g9gl_arr_normf_to_glint(fv[i]);
    } else if (pname == GL_TEXTURE_PRIORITY) {
        params[0] = g9gl_arr_normf_to_glint(fv[0]);
    } else {
        params[0] = (GLint)(fv[0] + 0.5f);
    }
}

void APIENTRY glTexEnvi(GLenum target, GLenum pname, GLint param) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u3(G9DL_TEX_ENVI, target, pname, (GLuint)param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_ENV) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (pname == GL_TEXTURE_ENV_MODE) {
        if (param == GL_MODULATE || param == GL_REPLACE) {
            ctx->tex_env_mode = (GLenum)param;
        } else if (param == GL_DECAL || param == GL_BLEND) {
            set_error(ctx, GL_INVALID_OPERATION);
        } else {
            set_error(ctx, GL_INVALID_ENUM);
        }
    } else {
        set_error(ctx, GL_INVALID_ENUM);
    }
}

void APIENTRY glTexEnvf(GLenum target, GLenum pname, GLfloat param) {
    GLint iparam = (param >= 0.0f && param <= 1.0e9f) ? (GLint)(param + 0.5f) : -1;
    glTexEnvi(target, pname, iparam);
}

void APIENTRY glTexEnviv(GLenum target, GLenum pname, const GLint *params) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (pname == GL_TEXTURE_ENV_COLOR) {
        float fv[4];
        if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
        fv[0] = norm_i32(params[0]); fv[1] = norm_i32(params[1]);
        fv[2] = norm_i32(params[2]); fv[3] = norm_i32(params[3]);
        if (dlist_compiling()) {
            dlist_rec_u2f4(G9DL_TEX_ENVFV, target, pname, fv);
            if (!dlist_exec_also()) return;
        }
        if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
        if (target != GL_TEXTURE_ENV) { set_error(ctx, GL_INVALID_ENUM); return; }
        for (unsigned i = 0u; i < 4u; i++) ctx->tex_env_color[i] = clamp01f(fv[i]);
        return;
    }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    glTexEnvi(target, pname, params[0]);
}

void APIENTRY glTexEnvfv(GLenum target, GLenum pname, const GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (pname == GL_TEXTURE_ENV_COLOR) {
        if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
        if (dlist_compiling()) {
            dlist_rec_u2f4(G9DL_TEX_ENVFV, target, pname, params);
            if (!dlist_exec_also()) return;
        }
        if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
        if (target != GL_TEXTURE_ENV) { set_error(ctx, GL_INVALID_ENUM); return; }
        for (unsigned i = 0u; i < 4u; i++) ctx->tex_env_color[i] = clamp01f(params[i]);
        return;
    }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    glTexEnvf(target, pname, params[0]);
}

void APIENTRY glGetTexEnvfv(GLenum target, GLenum pname, GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (target != GL_TEXTURE_ENV) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_TEXTURE_ENV_MODE) {
        params[0] = (GLfloat)ctx->tex_env_mode;
    } else if (pname == GL_TEXTURE_ENV_COLOR) {
        for (unsigned i = 0u; i < 4u; i++) params[i] = ctx->tex_env_color[i];
    } else {
        set_error(ctx, GL_INVALID_ENUM);
    }
}

void APIENTRY glGetTexEnviv(GLenum target, GLenum pname, GLint *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];
    GLenum prev_err;
    if (!ctx) return;
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    prev_err = ctx->error;
    glGetTexEnvfv(target, pname, fv);
    if (ctx->error != prev_err) return;
    if (pname == GL_TEXTURE_ENV_COLOR) {
        for (unsigned i = 0u; i < 4u; i++)
            params[i] = g9gl_arr_normf_to_glint(fv[i]);
    } else {
        params[0] = (GLint)(fv[0] + 0.5f);
    }
}

/* ---- Texture Coordinate Generation (glTexGen* / glGetTexGen*) ---- */

static int texgen_coord_idx(GLenum coord) {
    switch (coord) {
    case GL_S: return 0;
    case GL_T: return 1;
    case GL_R: return 2;
    case GL_Q: return 3;
    default: return -1;
    }
}

void APIENTRY glTexGeni(GLenum coord, GLenum pname, GLint param) {
    G9GlContext *ctx = active_ctx();
    int idx;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u3(G9DL_TEX_GENI, coord, pname, (GLuint)param);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = texgen_coord_idx(coord);
    if (idx < 0 || pname != GL_TEXTURE_GEN_MODE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (param == GL_OBJECT_LINEAR || param == GL_EYE_LINEAR ||
        (param == GL_SPHERE_MAP && idx < 2)) {
        ctx->texgen[idx].mode = (GLenum)param;
    } else {
        set_error(ctx, GL_INVALID_ENUM);
    }
}

void APIENTRY glTexGenf(GLenum coord, GLenum pname, GLfloat param) {
    GLint ip = (param >= 0.0f && param <= 1.0e9f) ? (GLint)(param + 0.5f) : -1;
    glTexGeni(coord, pname, ip);
}

void APIENTRY glTexGend(GLenum coord, GLenum pname, GLdouble param) {
    glTexGenf(coord, pname, (GLfloat)param);
}

void APIENTRY glTexGenfv(GLenum coord, GLenum pname, const GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    int idx;
    if (!ctx) return;
    if (pname == GL_TEXTURE_GEN_MODE) {
        if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
        glTexGenf(coord, pname, params[0]);
        return;
    }
    if (dlist_compiling()) {
        if (params) dlist_rec_u2f4(G9DL_TEX_GENFV, coord, pname, params);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = texgen_coord_idx(coord);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_OBJECT_PLANE) {
        for (unsigned j = 0u; j < 4u; j++) ctx->texgen[idx].obj_plane[j] = params[j];
    } else if (pname == GL_EYE_PLANE) {
        double invm[16];
        if (invert_mat4_double(invm, ctx->mv_stack[ctx->mv_top])) {
            for (unsigned j = 0u; j < 4u; j++) {
                ctx->texgen[idx].eye_plane[j] = (float)(
                    (double)params[0] * invm[j * 4u + 0u] +
                    (double)params[1] * invm[j * 4u + 1u] +
                    (double)params[2] * invm[j * 4u + 2u] +
                    (double)params[3] * invm[j * 4u + 3u]);
            }
        } else {
            for (unsigned j = 0u; j < 4u; j++) ctx->texgen[idx].eye_plane[j] = params[j];
        }
    } else {
        set_error(ctx, GL_INVALID_ENUM);
    }
}

void APIENTRY glTexGendv(GLenum coord, GLenum pname, const GLdouble *params) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_TEXTURE_GEN_MODE) {
        glTexGend(coord, pname, params[0]);
    } else {
        float fv[4] = { (float)params[0], (float)params[1], (float)params[2], (float)params[3] };
        glTexGenfv(coord, pname, fv);
    }
}

void APIENTRY glTexGeniv(GLenum coord, GLenum pname, const GLint *params) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_TEXTURE_GEN_MODE) {
        glTexGeni(coord, pname, params[0]);
    } else {
        float fv[4] = { (float)params[0], (float)params[1], (float)params[2], (float)params[3] };
        glTexGenfv(coord, pname, fv);
    }
}

void APIENTRY glGetTexGenfv(GLenum coord, GLenum pname, GLfloat *params) {
    G9GlContext *ctx = active_ctx();
    int idx;
    if (!ctx) return;
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    idx = texgen_coord_idx(coord);
    if (idx < 0) { set_error(ctx, GL_INVALID_ENUM); return; }
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (pname == GL_TEXTURE_GEN_MODE) {
        params[0] = (GLfloat)ctx->texgen[idx].mode;
    } else if (pname == GL_OBJECT_PLANE) {
        for (unsigned j = 0u; j < 4u; j++) params[j] = ctx->texgen[idx].obj_plane[j];
    } else if (pname == GL_EYE_PLANE) {
        for (unsigned j = 0u; j < 4u; j++) params[j] = ctx->texgen[idx].eye_plane[j];
    } else {
        set_error(ctx, GL_INVALID_ENUM);
    }
}

void APIENTRY glGetTexGendv(GLenum coord, GLenum pname, GLdouble *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];
    GLenum prev_err;
    if (!ctx) return;
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    prev_err = ctx->error;
    glGetTexGenfv(coord, pname, fv);
    if (ctx->error != prev_err) return;
    if (pname == GL_TEXTURE_GEN_MODE) {
        params[0] = (GLdouble)fv[0];
    } else {
        for (unsigned j = 0u; j < 4u; j++) params[j] = (GLdouble)fv[j];
    }
}

void APIENTRY glGetTexGeniv(GLenum coord, GLenum pname, GLint *params) {
    G9GlContext *ctx = active_ctx();
    GLfloat fv[4];
    GLenum prev_err;
    if (!ctx) return;
    if (!params) { set_error(ctx, GL_INVALID_VALUE); return; }
    prev_err = ctx->error;
    glGetTexGenfv(coord, pname, fv);
    if (ctx->error != prev_err) return;
    if (pname == GL_TEXTURE_GEN_MODE) {
        params[0] = (GLint)(fv[0] + 0.5f);
    } else {
        for (unsigned j = 0u; j < 4u; j++)
            params[j] = (fv[j] >= 0.0f) ? (GLint)(fv[j] + 0.5f) : (GLint)(fv[j] - 0.5f);
    }
}

/* ---- Depth, Blend, Alpha, Line/Point sizes ---- */

void APIENTRY glDepthFunc(GLenum func) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_DEPTH_FUNC, func);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (func >= GL_NEVER && func <= GL_ALWAYS)
        ctx->depth_func = func;
    else
        set_error(ctx, GL_INVALID_ENUM);
}

void APIENTRY glDepthMask(GLboolean flag) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_DEPTH_MASK, flag ? 1u : 0u);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->depth_mask = (flag != GL_FALSE) ? 1 : 0;
}

void APIENTRY glClearDepth(GLclampd depth) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f1(G9DL_CLEAR_DEPTH, (float)depth);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    ctx->clear_depth = clamp01f((float)depth);
}

static int is_valid_blend_sfactor(GLenum f) {
    switch (f) {
    case GL_ZERO: case GL_ONE:
    case GL_DST_COLOR: case GL_ONE_MINUS_DST_COLOR:
    case GL_SRC_ALPHA: case GL_ONE_MINUS_SRC_ALPHA:
    case GL_DST_ALPHA: case GL_ONE_MINUS_DST_ALPHA:
    case GL_SRC_ALPHA_SATURATE:
        return 1;
    default:
        return 0;
    }
}

static int is_valid_blend_dfactor(GLenum f) {
    switch (f) {
    case GL_ZERO: case GL_ONE:
    case GL_SRC_COLOR: case GL_ONE_MINUS_SRC_COLOR:
    case GL_SRC_ALPHA: case GL_ONE_MINUS_SRC_ALPHA:
    case GL_DST_ALPHA: case GL_ONE_MINUS_DST_ALPHA:
        return 1;
    default:
        return 0;
    }
}

void APIENTRY glBlendFunc(GLenum sfactor, GLenum dfactor) {
    G9GlContext *ctx = active_ctx();
    GLenum cs, cd;
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u2(G9DL_BLEND_FUNC, sfactor, dfactor);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!is_valid_blend_sfactor(sfactor) || !is_valid_blend_dfactor(dfactor)) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    cs = canonical_blend_factor(sfactor);
    cd = canonical_blend_factor(dfactor);
    if ((cs == GL_SRC_ALPHA && cd == GL_ONE_MINUS_SRC_ALPHA) ||
        (cs == GL_ONE && (cd == GL_ZERO || cd == GL_ONE)) ||
        (cs == GL_ZERO && (cd == GL_ONE_MINUS_SRC_COLOR || cd == GL_SRC_COLOR)) ||
        (cs == GL_DST_COLOR && cd == GL_ZERO)) {
        ctx->blend_src = sfactor;
        ctx->blend_dst = dfactor;
    } else {
        set_error(ctx, GL_INVALID_OPERATION);
    }
}

void APIENTRY glAlphaFunc(GLenum func, GLclampf ref) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_u1f1(G9DL_ALPHA_FUNC, func, ref);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (func < GL_NEVER || func > GL_ALWAYS) { set_error(ctx, GL_INVALID_ENUM); return; }
    ctx->alpha_func = func;
    ctx->alpha_ref = ref == ref ? clamp01f(ref) : 0.0f;
}

static void set_primitive_size(GLfloat size, int line) {
    G9GlContext *ctx = active_ctx();
    if (!ctx) return;
    if (dlist_compiling()) {
        dlist_rec_f1(line ? G9DL_LINE_WIDTH : G9DL_POINT_SIZE, size);
        if (!dlist_exec_also()) return;
    }
    if (ctx->in_begin) { set_error(ctx, GL_INVALID_OPERATION); return; }
    if (!(size > 0.0f) || !is_finite_f(size)) { set_error(ctx, GL_INVALID_VALUE); return; }
    if (line) ctx->line_width = size;
    else ctx->point_size = size;
}

void APIENTRY glLineWidth(GLfloat width) { set_primitive_size(width, 1); }
void APIENTRY glPointSize(GLfloat size) { set_primitive_size(size, 0); }

/* ---- Modular OpenGL 1.1 Subsystems ---- */

#include "lighting.h"
#include "pixel_transfer.h"
#include "select_feedback.h"
#include "evaluators.h"
#include "server_state.h"
#include "game_extras.h"
#include "native_draw.h"
#include "primitives.h"
#include "raster_pixels.h"
#include "display_list.h"

/* ---- DLL entry point (no CRT) ---- */

BOOL WINAPI DllMainCRTStartup(HINSTANCE module, DWORD reason, LPVOID reserved) {
    (void)module;
    if (reason == DLL_PROCESS_ATTACH) {
        g_data_anchor ^= 1u;
        DisableThreadLibraryCalls(module);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (reserved == NULL && g_ctx.allocated &&
            g_ctx.owner_thread == GetCurrentThreadId()) {
            g_current = NULL;
            free_all_textures(&g_ctx);
            dlist_free_all();
            g9_end();
            zero_bytes(&g_ctx, (unsigned)sizeof(g_ctx));
        }
    }
    return TRUE;
}
