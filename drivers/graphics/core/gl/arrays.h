/* Glass9x G9XGL OpenGL 1.1 Client Vertex Arrays, Pointer Queries & Draw Calls.
 *
 * Included twice by g9xgl.c:
 *   1. Before G9GlContext definition (declares G9GlArrayDesc and
 *      G9GlClientArrayState).
 *   2. With G9GL_ARRAYS_IMPL defined after emit_vertex() (defines all
 *      freestanding loaders, Khronos normalizers, query helpers, and the
 *      13 OpenGL 1.1 client-array API entry points).
 *
 * Pre-implementation failure mode analysis (documented prior to verification):
 *   1. OpenGL 1.1 Table 6.6 / 6.4 initial defaults: vertex/color/texcoord
 *      sizes default to 4 (not 3 or 2), types to GL_FLOAT, strides to 0,
 *      pointers to NULL, enables to GL_FALSE; current normal=(0,0,1),
 *      current index=1, edge flag=GL_TRUE, current texcoord=(0,0,0,1).
 *   2. Atomic parameter validation: invalid size/type/stride/format in
 *      *Pointer or glInterleavedArrays must leave all array state untouched;
 *      invalid mode/first/count/type/NULL-indices/NULL-enabled-pointer in
 *      glDrawArrays or glDrawElements must leave begin/end, current attrs,
 *      and framebuffer untouched without emitting any triangles.
 *   3. Begin/End semantics: glEnableClientState, glDisableClientState,
 *      *Pointer, glInterleavedArrays, glDrawArrays, glDrawElements, and
 *      glGetPointerv must fail with GL_INVALID_OPERATION inside Begin/End;
 *      glArrayElement is valid both inside and outside Begin/End (updating
 *      enabled non-vertex current attrs outside Begin/End, and rejecting
 *      negative indices with GL_INVALID_VALUE).
 *   4. Capability dispatch split: glEnable/glDisable must reject GL_*_ARRAY
 *      with GL_INVALID_ENUM; glEnableClientState/glDisableClientState must
 *      reject server caps with GL_INVALID_ENUM; glIsEnabled and
 *      glGet{Boolean,Integer,Float}v must accept all six GL_*_ARRAY enums.
 *   5. Stride handling: *Pointer(..., stride=0) reports stride 0 via queries
 *      while advancing by tightly packed size*sizeof(type); explicit stride>0
 *      advances by exact byte stride (including unaligned strides);
 *      glInterleavedArrays(..., stride=0) stores natural record stride s.
 *   6. Khronos Table 2.6 normalization: color & normal integer components
 *      normalize via (2*c+1)/(2^b-1) for signed and c/(2^b-1) for unsigned,
 *      evaluated in double precision to prevent 32-bit signed overflow on
 *      GL_INT and to avoid libgcc unsigned float helpers on i486; vertex,
 *      texcoord, and index arrays are never normalized.
 *   7. Partial component defaults & disabled arrays: color size=3 sets a=1;
 *      texcoord size<4 sets omitted (t,r,q) to (0,0,1); disabled arrays
 *      preserve and use current immediate-mode attributes unmodified.
 *   8. NULL pointer & disabled vertex array safety: count==0 draws nothing
 *      without dereferencing pointers; enabled array with NULL pointer on
 *      count>0 or glArrayElement fails atomically with GL_INVALID_OPERATION;
 *      disabled GL_VERTEX_ARRAY emits zero triangles.
 *   9. Unaligned access & i486 freestanding ABI: all multi-byte scalar loads
 *      use little-endian byte assembly (zero memcpy, zero strict-aliasing UB,
 *      zero libgcc helpers, pure i486 + x87 instructions).
 *  10. Legacy backend invariants: draws route through emit_vertex() ->
 *      submit_triangle(), preserving flags==0 g9_triangle() fast path and
 *      unchanged operation counts for GLDEMO.EXE and GLTEST.EXE.
 */

#ifndef G9GL_ARRAYS_TYPES_DEFINED
#define G9GL_ARRAYS_TYPES_DEFINED

#include <stddef.h>
#include <stdint.h>

#define G9GL_HAS_CLIENT_ARRAYS 1

typedef struct {
    int enabled;
    GLint size;
    GLenum type;
    GLsizei stride;
    const void *ptr;
} G9GlArrayDesc;

/* POD client vertex-array state (value-copyable for glPushClientAttrib). */
typedef struct {
    G9GlArrayDesc vertex;
    G9GlArrayDesc normal;
    G9GlArrayDesc color;
    G9GlArrayDesc index;
    G9GlArrayDesc texcoord;
    G9GlArrayDesc edge_flag;
} G9GlClientArrayState;

static void g9gl_arrays_init(G9GlClientArrayState *st);

#endif /* G9GL_ARRAYS_TYPES_DEFINED */

#if defined(G9GL_ARRAYS_IMPL) && !defined(G9GL_ARRAYS_IMPL_DEFINED)
#define G9GL_ARRAYS_IMPL_DEFINED

/* Compile-time verification of OpenGL 1.1 scalar sizes. */
typedef char g9gl_arr_chk_i8[(sizeof(GLbyte) == 1u) ? 1 : -1];
typedef char g9gl_arr_chk_u8[(sizeof(GLubyte) == 1u) ? 1 : -1];
typedef char g9gl_arr_chk_bool[(sizeof(GLboolean) == 1u) ? 1 : -1];
typedef char g9gl_arr_chk_i16[(sizeof(GLshort) == 2u) ? 1 : -1];
typedef char g9gl_arr_chk_u16[(sizeof(GLushort) == 2u) ? 1 : -1];
typedef char g9gl_arr_chk_i32[(sizeof(GLint) == 4u) ? 1 : -1];
typedef char g9gl_arr_chk_u32[(sizeof(GLuint) == 4u) ? 1 : -1];
typedef char g9gl_arr_chk_f32[(sizeof(GLfloat) == 4u) ? 1 : -1];
typedef char g9gl_arr_chk_f64[(sizeof(GLdouble) == 8u) ? 1 : -1];

static void g9gl_arrays_init(G9GlClientArrayState *st) {
    st->vertex.enabled = 0;
    st->vertex.size = 4;
    st->vertex.type = GL_FLOAT;
    st->vertex.stride = 0;
    st->vertex.ptr = NULL;

    st->normal.enabled = 0;
    st->normal.size = 3;
    st->normal.type = GL_FLOAT;
    st->normal.stride = 0;
    st->normal.ptr = NULL;

    st->color.enabled = 0;
    st->color.size = 4;
    st->color.type = GL_FLOAT;
    st->color.stride = 0;
    st->color.ptr = NULL;

    st->index.enabled = 0;
    st->index.size = 1;
    st->index.type = GL_FLOAT;
    st->index.stride = 0;
    st->index.ptr = NULL;

    st->texcoord.enabled = 0;
    st->texcoord.size = 4;
    st->texcoord.type = GL_FLOAT;
    st->texcoord.stride = 0;
    st->texcoord.ptr = NULL;

    st->edge_flag.enabled = 0;
    st->edge_flag.size = 1;
    st->edge_flag.type = GL_UNSIGNED_BYTE;
    st->edge_flag.stride = 0;
    st->edge_flag.ptr = NULL;
}

/* ---- Freestanding little-endian unaligned scalar loaders (no memcpy) ---- */

static GLbyte g9gl_arr_read_i8(const unsigned char *p) {
    union { unsigned char u; GLbyte s; } cvt;
    cvt.u = p[0];
    return cvt.s;
}

static GLubyte g9gl_arr_read_u8(const unsigned char *p) {
    return (GLubyte)p[0];
}

static GLushort g9gl_arr_read_u16(const unsigned char *p) {
    return (GLushort)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

static GLshort g9gl_arr_read_i16(const unsigned char *p) {
    union { GLushort u; GLshort s; } cvt;
    cvt.u = g9gl_arr_read_u16(p);
    return cvt.s;
}

static GLuint g9gl_arr_read_u32(const unsigned char *p) {
    return (GLuint)((unsigned)p[0] |
                    ((unsigned)p[1] << 8) |
                    ((unsigned)p[2] << 16) |
                    ((unsigned)p[3] << 24));
}

static GLint g9gl_arr_read_i32(const unsigned char *p) {
    union { GLuint u; GLint s; } cvt;
    cvt.u = g9gl_arr_read_u32(p);
    return cvt.s;
}

static GLfloat g9gl_arr_read_f32(const unsigned char *p) {
    union { GLuint u; GLfloat f; } cvt;
    cvt.u = g9gl_arr_read_u32(p);
    return cvt.f;
}

static GLdouble g9gl_arr_read_f64(const unsigned char *p) {
    union { unsigned char b[8]; GLdouble d; } cvt;
    cvt.b[0] = p[0];
    cvt.b[1] = p[1];
    cvt.b[2] = p[2];
    cvt.b[3] = p[3];
    cvt.b[4] = p[4];
    cvt.b[5] = p[5];
    cvt.b[6] = p[6];
    cvt.b[7] = p[7];
    return cvt.d;
}

/* Exact unsigned-32-to-double conversion using only signed 32-bit x87 loads
 * so -nostdlib i486 builds never emit libgcc conversion helpers. */
static double g9gl_arr_u32_to_double(GLuint u) {
    double lo = (double)(GLint)(u & 0x7FFFFFFFu);
    return ((u & 0x80000000u) != 0u) ? (lo + 2147483648.0) : lo;
}

static size_t g9gl_arr_type_size(GLenum type) {
    switch (type) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:
        return 1u;
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
        return 2u;
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_FLOAT:
        return 4u;
    case GL_DOUBLE:
        return 8u;
    default:
        return 0u;
    }
}

static size_t g9gl_arr_effective_stride(const G9GlArrayDesc *a) {
    if (a->stride > 0)
        return (size_t)a->stride;
    return (size_t)a->size * g9gl_arr_type_size(a->type);
}

/* Unnormalized scalar fetch (vertex, texcoord, color-index arrays). */
static float g9gl_arr_read_unnorm(GLenum type, const unsigned char *p) {
    switch (type) {
    case GL_UNSIGNED_BYTE:
        return (float)g9gl_arr_read_u8(p);
    case GL_SHORT:
        return (float)g9gl_arr_read_i16(p);
    case GL_INT:
        return (float)g9gl_arr_read_i32(p);
    case GL_FLOAT:
        return g9gl_arr_read_f32(p);
    case GL_DOUBLE:
        return (float)g9gl_arr_read_f64(p);
    default:
        return 0.0f;
    }
}

/* Normalized scalar fetch per Khronos OpenGL 1.1 Table 2.6 (color, normal). */
static float g9gl_arr_read_norm(GLenum type, const unsigned char *p) {
    switch (type) {
    case GL_BYTE: {
        int v = (int)g9gl_arr_read_i8(p);
        return (float)((double)(2 * v + 1) / 255.0);
    }
    case GL_UNSIGNED_BYTE:
        return (float)((double)g9gl_arr_read_u8(p) / 255.0);
    case GL_SHORT: {
        int v = (int)g9gl_arr_read_i16(p);
        return (float)((double)(2 * v + 1) / 65535.0);
    }
    case GL_UNSIGNED_SHORT:
        return (float)((double)g9gl_arr_read_u16(p) / 65535.0);
    case GL_INT: {
        double v = (double)g9gl_arr_read_i32(p);
        return (float)((2.0 * v + 1.0) / 4294967295.0);
    }
    case GL_UNSIGNED_INT:
        return (float)(g9gl_arr_u32_to_double(g9gl_arr_read_u32(p)) / 4294967295.0);
    case GL_FLOAT:
        return g9gl_arr_read_f32(p);
    case GL_DOUBLE:
        return (float)g9gl_arr_read_f64(p);
    default:
        return 0.0f;
    }
}

/* OpenGL 1.1 Section 6.1.2 float -> GLint conversion for normalized color/normal. */
static GLint g9gl_arr_normf_to_glint(float f) {
    double d;
    if (f >= 1.0f)
        return 2147483647;
    if (f <= -1.0f)
        return (-2147483647 - 1);
    if (!(f > -1.0f && f < 1.0f))
        return 0;
    d = (4294967295.0 * (double)f - 1.0) * 0.5;
    if (d >= 0.0)
        return (GLint)(d + 0.5);
    if (d >= -0.5)
        return 0;
    return (GLint)(d - 0.5);
}

static int g9gl_arr_prim_kind(GLenum mode) {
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
        return 1;
    default:
        return 0;
    }
}

static int g9gl_arr_enabled_ptrs_valid(const G9GlClientArrayState *st) {
    if (st->vertex.enabled && !st->vertex.ptr)
        return 0;
    if (st->normal.enabled && !st->normal.ptr)
        return 0;
    if (st->color.enabled && !st->color.ptr)
        return 0;
    if (st->index.enabled && !st->index.ptr)
        return 0;
    if (st->texcoord.enabled && !st->texcoord.ptr)
        return 0;
    if (st->edge_flag.enabled && !st->edge_flag.ptr)
        return 0;
    return 1;
}

/* Transfer element idx of all enabled arrays (caller has validated pointers). */
static void g9gl_arr_transfer_element(G9GlContext *ctx, unsigned elem_idx) {
    const G9GlClientArrayState *st = &ctx->arrays;
    size_t idx = (size_t)elem_idx;

    if (st->edge_flag.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->edge_flag);
        const unsigned char *p = (const unsigned char *)st->edge_flag.ptr + idx * stride;
        ctx->cur_edge_flag = (g9gl_arr_read_u8(p) != 0u) ? 1 : 0;
    }

    if (st->texcoord.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->texcoord);
        size_t comp_sz = g9gl_arr_type_size(st->texcoord.type);
        const unsigned char *p = (const unsigned char *)st->texcoord.ptr + idx * stride;
        GLint sz = st->texcoord.size;
        ctx->cur_texcoord[0] = g9gl_arr_read_unnorm(st->texcoord.type, p);
        ctx->cur_texcoord[1] = (sz >= 2) ? g9gl_arr_read_unnorm(st->texcoord.type, p + comp_sz) : 0.0f;
        ctx->cur_texcoord[2] = (sz >= 3) ? g9gl_arr_read_unnorm(st->texcoord.type, p + comp_sz * 2u) : 0.0f;
        ctx->cur_texcoord[3] = (sz >= 4) ? g9gl_arr_read_unnorm(st->texcoord.type, p + comp_sz * 3u) : 1.0f;
    }

    if (st->color.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->color);
        size_t comp_sz = g9gl_arr_type_size(st->color.type);
        const unsigned char *p = (const unsigned char *)st->color.ptr + idx * stride;
        ctx->cur_color[0] = g9gl_arr_read_norm(st->color.type, p);
        ctx->cur_color[1] = g9gl_arr_read_norm(st->color.type, p + comp_sz);
        ctx->cur_color[2] = g9gl_arr_read_norm(st->color.type, p + comp_sz * 2u);
        ctx->cur_color[3] = (st->color.size >= 4)
                                ? g9gl_arr_read_norm(st->color.type, p + comp_sz * 3u)
                                : 1.0f;
        light_color_material_sync(ctx->cur_color);
    }

    if (st->index.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->index);
        const unsigned char *p = (const unsigned char *)st->index.ptr + idx * stride;
        ctx->cur_index = g9gl_arr_read_unnorm(st->index.type, p);
    }

    if (st->normal.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->normal);
        size_t comp_sz = g9gl_arr_type_size(st->normal.type);
        const unsigned char *p = (const unsigned char *)st->normal.ptr + idx * stride;
        ctx->cur_normal[0] = g9gl_arr_read_norm(st->normal.type, p);
        ctx->cur_normal[1] = g9gl_arr_read_norm(st->normal.type, p + comp_sz);
        ctx->cur_normal[2] = g9gl_arr_read_norm(st->normal.type, p + comp_sz * 2u);
    }

    if (st->vertex.enabled && ctx->in_begin) {
        size_t stride = g9gl_arr_effective_stride(&st->vertex);
        size_t comp_sz = g9gl_arr_type_size(st->vertex.type);
        const unsigned char *p = (const unsigned char *)st->vertex.ptr + idx * stride;
        GLint sz = st->vertex.size;
        float vx = g9gl_arr_read_unnorm(st->vertex.type, p);
        float vy = g9gl_arr_read_unnorm(st->vertex.type, p + comp_sz);
        float vz = (sz >= 3) ? g9gl_arr_read_unnorm(st->vertex.type, p + comp_sz * 2u) : 0.0f;
        float vw = (sz >= 4) ? g9gl_arr_read_unnorm(st->vertex.type, p + comp_sz * 3u) : 1.0f;
        emit_vertex(ctx, vx, vy, vz, vw);
    }
}

/* ---- Query dispatch helpers called by g9xgl.c ---- */

static int g9gl_arrays_is_enabled(const G9GlContext *ctx, GLenum cap, GLboolean *out) {
    switch (cap) {
    case GL_VERTEX_ARRAY:
        *out = ctx->arrays.vertex.enabled ? GL_TRUE : GL_FALSE;
        return 1;
    case GL_NORMAL_ARRAY:
        *out = ctx->arrays.normal.enabled ? GL_TRUE : GL_FALSE;
        return 1;
    case GL_COLOR_ARRAY:
        *out = ctx->arrays.color.enabled ? GL_TRUE : GL_FALSE;
        return 1;
    case GL_INDEX_ARRAY:
        *out = ctx->arrays.index.enabled ? GL_TRUE : GL_FALSE;
        return 1;
    case GL_TEXTURE_COORD_ARRAY:
        *out = ctx->arrays.texcoord.enabled ? GL_TRUE : GL_FALSE;
        return 1;
    case GL_EDGE_FLAG_ARRAY:
        *out = ctx->arrays.edge_flag.enabled ? GL_TRUE : GL_FALSE;
        return 1;
    default:
        return 0;
    }
}

static int g9gl_arrays_get_scalar_int(const G9GlContext *ctx, GLenum pname, GLint *out) {
    switch (pname) {
    case GL_VERTEX_ARRAY:
        *out = ctx->arrays.vertex.enabled ? 1 : 0;
        return 1;
    case GL_NORMAL_ARRAY:
        *out = ctx->arrays.normal.enabled ? 1 : 0;
        return 1;
    case GL_COLOR_ARRAY:
        *out = ctx->arrays.color.enabled ? 1 : 0;
        return 1;
    case GL_INDEX_ARRAY:
        *out = ctx->arrays.index.enabled ? 1 : 0;
        return 1;
    case GL_TEXTURE_COORD_ARRAY:
        *out = ctx->arrays.texcoord.enabled ? 1 : 0;
        return 1;
    case GL_EDGE_FLAG_ARRAY:
        *out = ctx->arrays.edge_flag.enabled ? 1 : 0;
        return 1;
    case GL_VERTEX_ARRAY_SIZE:
        *out = ctx->arrays.vertex.size;
        return 1;
    case GL_VERTEX_ARRAY_TYPE:
        *out = (GLint)ctx->arrays.vertex.type;
        return 1;
    case GL_VERTEX_ARRAY_STRIDE:
        *out = (GLint)ctx->arrays.vertex.stride;
        return 1;
    case GL_NORMAL_ARRAY_TYPE:
        *out = (GLint)ctx->arrays.normal.type;
        return 1;
    case GL_NORMAL_ARRAY_STRIDE:
        *out = (GLint)ctx->arrays.normal.stride;
        return 1;
    case GL_COLOR_ARRAY_SIZE:
        *out = ctx->arrays.color.size;
        return 1;
    case GL_COLOR_ARRAY_TYPE:
        *out = (GLint)ctx->arrays.color.type;
        return 1;
    case GL_COLOR_ARRAY_STRIDE:
        *out = (GLint)ctx->arrays.color.stride;
        return 1;
    case GL_INDEX_ARRAY_TYPE:
        *out = (GLint)ctx->arrays.index.type;
        return 1;
    case GL_INDEX_ARRAY_STRIDE:
        *out = (GLint)ctx->arrays.index.stride;
        return 1;
    case GL_TEXTURE_COORD_ARRAY_SIZE:
        *out = ctx->arrays.texcoord.size;
        return 1;
    case GL_TEXTURE_COORD_ARRAY_TYPE:
        *out = (GLint)ctx->arrays.texcoord.type;
        return 1;
    case GL_TEXTURE_COORD_ARRAY_STRIDE:
        *out = (GLint)ctx->arrays.texcoord.stride;
        return 1;
    case GL_EDGE_FLAG_ARRAY_STRIDE:
        *out = (GLint)ctx->arrays.edge_flag.stride;
        return 1;
    case GL_EDGE_FLAG:
        *out = ctx->cur_edge_flag ? 1 : 0;
        return 1;
    default:
        return 0;
    }
}

static void g9gl_set_client_state(GLenum array, int enable) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    switch (array) {
    case GL_VERTEX_ARRAY:
        ctx->arrays.vertex.enabled = enable;
        break;
    case GL_NORMAL_ARRAY:
        ctx->arrays.normal.enabled = enable;
        break;
    case GL_COLOR_ARRAY:
        ctx->arrays.color.enabled = enable;
        break;
    case GL_INDEX_ARRAY:
        ctx->arrays.index.enabled = enable;
        break;
    case GL_TEXTURE_COORD_ARRAY:
        ctx->arrays.texcoord.enabled = enable;
        break;
    case GL_EDGE_FLAG_ARRAY:
        ctx->arrays.edge_flag.enabled = enable;
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        break;
    }
}

void APIENTRY glEnableClientState(GLenum array) {
    g9gl_set_client_state(array, 1);
}

void APIENTRY glDisableClientState(GLenum array) {
    g9gl_set_client_state(array, 0);
}

void APIENTRY glVertexPointer(GLint size, GLenum type, GLsizei stride,
                              const GLvoid *pointer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (size < 2 || size > 4) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (type != GL_SHORT && type != GL_INT &&
        type != GL_FLOAT && type != GL_DOUBLE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (stride < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->arrays.vertex.size = size;
    ctx->arrays.vertex.type = type;
    ctx->arrays.vertex.stride = stride;
    ctx->arrays.vertex.ptr = pointer;
}

void APIENTRY glNormalPointer(GLenum type, GLsizei stride,
                              const GLvoid *pointer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (type != GL_BYTE && type != GL_SHORT && type != GL_INT &&
        type != GL_FLOAT && type != GL_DOUBLE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (stride < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->arrays.normal.size = 3;
    ctx->arrays.normal.type = type;
    ctx->arrays.normal.stride = stride;
    ctx->arrays.normal.ptr = pointer;
}

void APIENTRY glColorPointer(GLint size, GLenum type, GLsizei stride,
                             const GLvoid *pointer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (size != 3 && size != 4) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (type != GL_BYTE && type != GL_UNSIGNED_BYTE &&
        type != GL_SHORT && type != GL_UNSIGNED_SHORT &&
        type != GL_INT && type != GL_UNSIGNED_INT &&
        type != GL_FLOAT && type != GL_DOUBLE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (stride < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->arrays.color.size = size;
    ctx->arrays.color.type = type;
    ctx->arrays.color.stride = stride;
    ctx->arrays.color.ptr = pointer;
}

void APIENTRY glIndexPointer(GLenum type, GLsizei stride,
                             const GLvoid *pointer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (type != GL_UNSIGNED_BYTE && type != GL_SHORT && type != GL_INT &&
        type != GL_FLOAT && type != GL_DOUBLE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (stride < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->arrays.index.size = 1;
    ctx->arrays.index.type = type;
    ctx->arrays.index.stride = stride;
    ctx->arrays.index.ptr = pointer;
}

void APIENTRY glTexCoordPointer(GLint size, GLenum type, GLsizei stride,
                                const GLvoid *pointer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (size < 1 || size > 4) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (type != GL_SHORT && type != GL_INT &&
        type != GL_FLOAT && type != GL_DOUBLE) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (stride < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->arrays.texcoord.size = size;
    ctx->arrays.texcoord.type = type;
    ctx->arrays.texcoord.stride = stride;
    ctx->arrays.texcoord.ptr = pointer;
}

void APIENTRY glEdgeFlagPointer(GLsizei stride, const GLvoid *pointer) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (stride < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    ctx->arrays.edge_flag.size = 1;
    ctx->arrays.edge_flag.type = GL_UNSIGNED_BYTE;
    ctx->arrays.edge_flag.stride = stride;
    ctx->arrays.edge_flag.ptr = pointer;
}

void APIENTRY glInterleavedArrays(GLenum format, GLsizei stride,
                                  const GLvoid *pointer) {
    G9GlContext *ctx = active_ctx();
    int et = 0, ec = 0, en = 0;
    GLint st = 0, sc = 0, sv = 0;
    GLenum tc = GL_FLOAT;
    size_t pc = 0u, pn = 0u, pv = 0u;
    GLsizei nat_stride = 0;
    GLsizei eff_stride;
    uintptr_t base;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    /* Khronos OpenGL 1.1 Table 2.5 (f = sizeof(GLfloat) = 4, c = 4). */
    switch (format) {
    case GL_V2F:
        sv = 2; pv = 0u; nat_stride = 8;
        break;
    case GL_V3F:
        sv = 3; pv = 0u; nat_stride = 12;
        break;
    case GL_C4UB_V2F:
        ec = 1; sc = 4; tc = GL_UNSIGNED_BYTE; pc = 0u;
        sv = 2; pv = 4u; nat_stride = 12;
        break;
    case GL_C4UB_V3F:
        ec = 1; sc = 4; tc = GL_UNSIGNED_BYTE; pc = 0u;
        sv = 3; pv = 4u; nat_stride = 16;
        break;
    case GL_C3F_V3F:
        ec = 1; sc = 3; tc = GL_FLOAT; pc = 0u;
        sv = 3; pv = 12u; nat_stride = 24;
        break;
    case GL_N3F_V3F:
        en = 1; pn = 0u;
        sv = 3; pv = 12u; nat_stride = 24;
        break;
    case GL_C4F_N3F_V3F:
        ec = 1; sc = 4; tc = GL_FLOAT; pc = 0u;
        en = 1; pn = 16u;
        sv = 3; pv = 28u; nat_stride = 40;
        break;
    case GL_T2F_V3F:
        et = 1; st = 2;
        sv = 3; pv = 8u; nat_stride = 20;
        break;
    case GL_T4F_V4F:
        et = 1; st = 4;
        sv = 4; pv = 16u; nat_stride = 32;
        break;
    case GL_T2F_C4UB_V3F:
        et = 1; st = 2;
        ec = 1; sc = 4; tc = GL_UNSIGNED_BYTE; pc = 8u;
        sv = 3; pv = 12u; nat_stride = 24;
        break;
    case GL_T2F_C3F_V3F:
        et = 1; st = 2;
        ec = 1; sc = 3; tc = GL_FLOAT; pc = 8u;
        sv = 3; pv = 20u; nat_stride = 32;
        break;
    case GL_T2F_N3F_V3F:
        et = 1; st = 2;
        en = 1; pn = 8u;
        sv = 3; pv = 20u; nat_stride = 32;
        break;
    case GL_T2F_C4F_N3F_V3F:
        et = 1; st = 2;
        ec = 1; sc = 4; tc = GL_FLOAT; pc = 8u;
        en = 1; pn = 24u;
        sv = 3; pv = 36u; nat_stride = 48;
        break;
    case GL_T4F_C4F_N3F_V4F:
        et = 1; st = 4;
        ec = 1; sc = 4; tc = GL_FLOAT; pc = 16u;
        en = 1; pn = 32u;
        sv = 4; pv = 44u; nat_stride = 60;
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }

    if (stride < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    eff_stride = (stride == 0) ? nat_stride : stride;
    base = (uintptr_t)pointer;

    ctx->arrays.edge_flag.enabled = 0;
    ctx->arrays.index.enabled = 0;

    if (et) {
        ctx->arrays.texcoord.enabled = 1;
        ctx->arrays.texcoord.size = st;
        ctx->arrays.texcoord.type = GL_FLOAT;
        ctx->arrays.texcoord.stride = eff_stride;
        ctx->arrays.texcoord.ptr = (const void *)base;
    } else {
        ctx->arrays.texcoord.enabled = 0;
    }

    if (ec) {
        ctx->arrays.color.enabled = 1;
        ctx->arrays.color.size = sc;
        ctx->arrays.color.type = tc;
        ctx->arrays.color.stride = eff_stride;
        ctx->arrays.color.ptr = (const void *)(base + pc);
    } else {
        ctx->arrays.color.enabled = 0;
    }

    if (en) {
        ctx->arrays.normal.enabled = 1;
        ctx->arrays.normal.size = 3;
        ctx->arrays.normal.type = GL_FLOAT;
        ctx->arrays.normal.stride = eff_stride;
        ctx->arrays.normal.ptr = (const void *)(base + pn);
    } else {
        ctx->arrays.normal.enabled = 0;
    }

    ctx->arrays.vertex.enabled = 1;
    ctx->arrays.vertex.size = sv;
    ctx->arrays.vertex.type = GL_FLOAT;
    ctx->arrays.vertex.stride = eff_stride;
    ctx->arrays.vertex.ptr = (const void *)(base + pv);
}

/* Dereference element idx into display list recording commands (OpenGL 1.1 5.4). */
static void g9gl_arr_compile_element(G9GlContext *ctx, unsigned elem_idx) {
    const G9GlClientArrayState *st = &ctx->arrays;
    size_t idx = (size_t)elem_idx;

    if (st->edge_flag.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->edge_flag);
        const unsigned char *p = (const unsigned char *)st->edge_flag.ptr + idx * stride;
        dlist_rec_u1(G9DL_EDGE_FLAG, (g9gl_arr_read_u8(p) != 0u) ? 1u : 0u);
    }
    if (st->texcoord.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->texcoord);
        size_t comp_sz = g9gl_arr_type_size(st->texcoord.type);
        const unsigned char *p = (const unsigned char *)st->texcoord.ptr + idx * stride;
        GLint sz = st->texcoord.size;
        float s = g9gl_arr_read_unnorm(st->texcoord.type, p);
        float t = (sz >= 2) ? g9gl_arr_read_unnorm(st->texcoord.type, p + comp_sz) : 0.0f;
        float r = (sz >= 3) ? g9gl_arr_read_unnorm(st->texcoord.type, p + comp_sz * 2u) : 0.0f;
        float q = (sz >= 4) ? g9gl_arr_read_unnorm(st->texcoord.type, p + comp_sz * 3u) : 1.0f;
        dlist_rec_f4(G9DL_TEXCOORD4F, s, t, r, q);
    }
    if (st->color.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->color);
        size_t comp_sz = g9gl_arr_type_size(st->color.type);
        const unsigned char *p = (const unsigned char *)st->color.ptr + idx * stride;
        float cr = g9gl_arr_read_norm(st->color.type, p);
        float cg = g9gl_arr_read_norm(st->color.type, p + comp_sz);
        float cb = g9gl_arr_read_norm(st->color.type, p + comp_sz * 2u);
        float ca = (st->color.size >= 4)
                       ? g9gl_arr_read_norm(st->color.type, p + comp_sz * 3u)
                       : 1.0f;
        dlist_rec_f4(G9DL_COLOR4F, cr, cg, cb, ca);
    }
    if (st->index.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->index);
        const unsigned char *p = (const unsigned char *)st->index.ptr + idx * stride;
        dlist_rec_f1(G9DL_INDEXF, g9gl_arr_read_unnorm(st->index.type, p));
    }
    if (st->normal.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->normal);
        size_t comp_sz = g9gl_arr_type_size(st->normal.type);
        const unsigned char *p = (const unsigned char *)st->normal.ptr + idx * stride;
        float nx = g9gl_arr_read_norm(st->normal.type, p);
        float ny = g9gl_arr_read_norm(st->normal.type, p + comp_sz);
        float nz = g9gl_arr_read_norm(st->normal.type, p + comp_sz * 2u);
        dlist_rec_f3(G9DL_NORMAL3F, nx, ny, nz);
    }
    if (st->vertex.enabled) {
        size_t stride = g9gl_arr_effective_stride(&st->vertex);
        size_t comp_sz = g9gl_arr_type_size(st->vertex.type);
        const unsigned char *p = (const unsigned char *)st->vertex.ptr + idx * stride;
        GLint sz = st->vertex.size;
        float vx = g9gl_arr_read_unnorm(st->vertex.type, p);
        float vy = g9gl_arr_read_unnorm(st->vertex.type, p + comp_sz);
        float vz = (sz >= 3) ? g9gl_arr_read_unnorm(st->vertex.type, p + comp_sz * 2u) : 0.0f;
        float vw = (sz >= 4) ? g9gl_arr_read_unnorm(st->vertex.type, p + comp_sz * 3u) : 1.0f;
        dlist_rec_f4(G9DL_VERTEX4F, vx, vy, vz, vw);
    }
}

void APIENTRY glArrayElement(GLint i) {
    G9GlContext *ctx = active_ctx();
    if (!ctx)
        return;
    if (i < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!g9gl_arr_enabled_ptrs_valid(&ctx->arrays)) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (dlist_compiling()) {
        g9gl_arr_compile_element(ctx, (unsigned)i);
        if (!dlist_exec_also())
            return;
    }
    g9gl_arr_transfer_element(ctx, (unsigned)i);
}

void APIENTRY glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    G9GlContext *ctx = active_ctx();
    int prim_kind;
    unsigned k, base_idx, n;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    prim_kind = g9gl_arr_prim_kind(mode);
    if (prim_kind == 0) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (first < 0 || count < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (count == 0)
        return;
    if (!g9gl_arr_enabled_ptrs_valid(&ctx->arrays)) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    base_idx = (unsigned)first;
    n = (unsigned)count;

    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_BEGIN, mode);
        for (k = 0u; k < n; k++)
            g9gl_arr_compile_element(ctx, base_idx + k);
        dlist_rec_op0(G9DL_END);
        if (!dlist_exec_also())
            return;
    }

    game_line_stipple_reset();
    sf_reset_line_flag();
    update_mvp(ctx);
    ctx->in_begin = 1;
    ctx->prim_mode = mode;
    native_begin(ctx);
    ctx->prim_count = 0u;
    ctx->strip_parity = 0u;

    for (k = 0u; k < n; k++)
        g9gl_arr_transfer_element(ctx, base_idx + k);

    native_end(ctx);
    if (ctx->prim_mode == GL_LINE_LOOP && ctx->prim_count == 2u)
        submit_line(ctx, &ctx->v_buf[0], &ctx->v_first);

    ctx->in_begin = 0;
    ctx->prim_count = 0u;
    ctx->strip_parity = 0u;
}

void APIENTRY glDrawElements(GLenum mode, GLsizei count, GLenum type,
                             const GLvoid *indices) {
    G9GlContext *ctx = active_ctx();
    int prim_kind;
    unsigned k, n;
    const unsigned char *idx_bytes;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    prim_kind = g9gl_arr_prim_kind(mode);
    if (prim_kind == 0) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (count < 0) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (type != GL_UNSIGNED_BYTE &&
        type != GL_UNSIGNED_SHORT &&
        type != GL_UNSIGNED_INT) {
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }
    if (count == 0)
        return;
    if (!indices) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }
    if (!g9gl_arr_enabled_ptrs_valid(&ctx->arrays)) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }

    idx_bytes = (const unsigned char *)indices;
    n = (unsigned)count;

    if (dlist_compiling()) {
        dlist_rec_u1(G9DL_BEGIN, mode);
        if (type == GL_UNSIGNED_BYTE) {
            for (k = 0u; k < n; k++)
                g9gl_arr_compile_element(ctx, (unsigned)g9gl_arr_read_u8(idx_bytes + (size_t)k));
        } else if (type == GL_UNSIGNED_SHORT) {
            for (k = 0u; k < n; k++)
                g9gl_arr_compile_element(ctx, (unsigned)g9gl_arr_read_u16(idx_bytes + (size_t)k * 2u));
        } else {
            for (k = 0u; k < n; k++)
                g9gl_arr_compile_element(ctx, (unsigned)g9gl_arr_read_u32(idx_bytes + (size_t)k * 4u));
        }
        dlist_rec_op0(G9DL_END);
        if (!dlist_exec_also())
            return;
    }

    game_line_stipple_reset();
    sf_reset_line_flag();
    update_mvp(ctx);
    ctx->in_begin = 1;
    ctx->prim_mode = mode;
    native_begin(ctx);
    ctx->prim_count = 0u;
    ctx->strip_parity = 0u;

    if (type == GL_UNSIGNED_BYTE) {
        for (k = 0u; k < n; k++)
            g9gl_arr_transfer_element(ctx, (unsigned)g9gl_arr_read_u8(idx_bytes + (size_t)k));
    } else if (type == GL_UNSIGNED_SHORT) {
        for (k = 0u; k < n; k++)
            g9gl_arr_transfer_element(ctx, (unsigned)g9gl_arr_read_u16(idx_bytes + (size_t)k * 2u));
    } else {
        for (k = 0u; k < n; k++)
            g9gl_arr_transfer_element(ctx, (unsigned)g9gl_arr_read_u32(idx_bytes + (size_t)k * 4u));
    }

    native_end(ctx);
    if (ctx->prim_mode == GL_LINE_LOOP && ctx->prim_count == 2u)
        submit_line(ctx, &ctx->v_buf[0], &ctx->v_first);

    ctx->in_begin = 0;
    ctx->prim_count = 0u;
    ctx->strip_parity = 0u;
}

void APIENTRY glGetPointerv(GLenum pname, GLvoid **params) {
    G9GlContext *ctx = active_ctx();
    const void *p;

    if (!ctx)
        return;
    if (ctx->in_begin) {
        set_error(ctx, GL_INVALID_OPERATION);
        return;
    }
    if (!params) {
        set_error(ctx, GL_INVALID_VALUE);
        return;
    }

    switch (pname) {
    case GL_VERTEX_ARRAY_POINTER:
        p = ctx->arrays.vertex.ptr;
        break;
    case GL_NORMAL_ARRAY_POINTER:
        p = ctx->arrays.normal.ptr;
        break;
    case GL_COLOR_ARRAY_POINTER:
        p = ctx->arrays.color.ptr;
        break;
    case GL_INDEX_ARRAY_POINTER:
        p = ctx->arrays.index.ptr;
        break;
    case GL_TEXTURE_COORD_ARRAY_POINTER:
        p = ctx->arrays.texcoord.ptr;
        break;
    case GL_EDGE_FLAG_ARRAY_POINTER:
        p = ctx->arrays.edge_flag.ptr;
        break;
    case GL_FEEDBACK_BUFFER_POINTER:
        p = sf_get_feedback_ptr();
        break;
    case GL_SELECTION_BUFFER_POINTER:
        p = sf_get_select_ptr();
        break;
    default:
        set_error(ctx, GL_INVALID_ENUM);
        return;
    }

    *params = (GLvoid *)(uintptr_t)p;
}

#endif /* G9GL_ARRAYS_IMPL */
