/* Typed METHOD_BUFFERED kernel/user ABI for GXP_IOCTL_GPU (Windows 2000/XP x86).
 *
 * Include <windows.h> or <ddk/ntddk.h> (or a host test shim defining ULONG)
 * and ../../include/gxp.h before this header.
 *
 * All fields are 32-bit unsigned little-endian integers. No pointers, guest
 * addresses, user-selected I/O port numbers, or arbitrary opcodes cross this
 * boundary. Uploads and geometry use at most 64 KiB of payload.
 * Negotiated pixel reads allow a 512 KiB output buffer.
 */
#ifndef GLASSXP_GPU_ABI_H
#define GLASSXP_GPU_ABI_H

#define GXP_GPU_ABI_VERSION      1u
#define GXP_GPU_MAX_CHUNK_WORDS  16384u  /* 64 KiB upload/geometry payload ceiling */
#define GXP_GPU_MAX_READ_WORDS   131072u /* 512 KiB bounded readback ceiling (G9_MAX_TEXELS) */
#define GXP_GPU_MAX_BATCH_DRAWS  60u     /* matches overlay G9_GROUP_LIMIT */
#define GXP_GPU_MAX_IOCTL_BYTES  (36u + (GXP_GPU_MAX_CHUNK_WORDS * 4u))

#define GXP_GPU_BATCH_FLAG_DRAIN 0x00000001u

/* Whitelisted typed operations for GXP_IOCTL_GPU. */
#define GXP_GPU_OP_PROBE             1u
#define GXP_GPU_OP_OPEN              2u
#define GXP_GPU_OP_CLOSE             3u
#define GXP_GPU_OP_CLEAR             4u
#define GXP_GPU_OP_Z_CLEAR           5u
#define GXP_GPU_OP_DRAW              6u
#define GXP_GPU_OP_DRAW_EX           7u
#define GXP_GPU_OP_DRAW_FX           8u
#define GXP_GPU_OP_UPLOAD_BEGIN      9u
#define GXP_GPU_OP_UPLOAD_CHUNK      10u
#define GXP_GPU_OP_UPLOAD_ABORT      11u
#define GXP_GPU_OP_BIND_TEXTURE      12u
#define GXP_GPU_OP_TEXTURE_INLINE    13u
#define GXP_GPU_OP_RECT_FILL         14u
#define GXP_GPU_OP_RECT_COPY         15u
#define GXP_GPU_OP_RECT_COPY_INLINE  16u
#define GXP_GPU_OP_READ_PIXELS       17u
#define GXP_GPU_OP_SHOW              18u
#define GXP_GPU_OP_DRAIN             19u
#define GXP_GPU_OP_GEOMETRY          20u
#define GXP_GPU_OP_DRAW_BATCH        21u

/* Upload kinds for GXP_GPU_OP_UPLOAD_BEGIN. */
#define GXP_GPU_UPLOAD_IMAGE         1u
#define GXP_GPU_UPLOAD_CHAIN         2u

/* Capability bits returned by GXP_GPU_OP_OPEN. */
#define GXP_GPU_CAP_STREAM           0x00000001u
#define GXP_GPU_CAP_GROUPS           0x00000002u
#define GXP_GPU_CAP_CHAIN            0x00000004u
#define GXP_GPU_CAP_GEOMETRY         0x00000008u
#define GXP_GPU_CAP_LARGE_READ       0x00000010u
#define GXP_GPU_CAP_BATCH            0x00000020u

/* Probe status flags returned by GXP_GPU_OP_PROBE. */
#define GXP_GPU_PROBE_MAGIC_OK       0x00000001u
#define GXP_GPU_PROBE_HW_T6031       0x00000002u
#define GXP_GPU_PROBE_COMPARATOR     0x00000004u
#define GXP_GPU_PROBE_SESSION_OPEN   0x00000008u
#define GXP_GPU_PROBE_STREAM         0x00000010u
#define GXP_GPU_PROBE_GROUPS         0x00000020u
#define GXP_GPU_PROBE_CHAIN          0x00000040u
#define GXP_GPU_PROBE_GEOMETRY       0x00000080u

typedef struct {
    ULONG version;
    ULONG op;
    ULONG flags;
    ULONG reserved;
} GXP_GPU_REQ_HDR;

typedef struct {
    ULONG version;
    ULONG flags;
    ULONG magic;
    ULONG adapter;
    ULONG timing;
    ULONG max_w;
    ULONG max_h;
    ULONG max_chunk_words;
} GXP_GPU_PROBE_RESP;

typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG width;
    ULONG height;
} GXP_GPU_OPEN_REQ;

typedef struct {
    ULONG version;
    ULONG caps;
    ULONG adapter;
    ULONG width;
    ULONG height;
    ULONG max_chunk_words;
} GXP_GPU_OPEN_RESP;

typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG argb;
} GXP_GPU_CLEAR_REQ;

typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG depth;
} GXP_GPU_Z_CLEAR_REQ;

typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG words[9];
} GXP_GPU_DRAW_REQ;

typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG words[19];
} GXP_GPU_DRAW_EX_REQ;

typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG words[22];
} GXP_GPU_DRAW_FX_REQ;

typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG kind;
    ULONG width;
    ULONG height;
} GXP_GPU_UPLOAD_BEGIN_REQ;

/* Followed immediately by word_count 32-bit little-endian words. */
typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG word_count;
} GXP_GPU_UPLOAD_CHUNK_HDR;

/* Followed immediately by width * height 32-bit little-endian ARGB words. */
typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG width;
    ULONG height;
} GXP_GPU_TEXTURE_INLINE_HDR;

/* For RECT_FILL and RECT_COPY: exact struct size.
 * For RECT_COPY_INLINE: followed immediately by w * h 32-bit ARGB words. */
typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG x;
    ULONG y;
    ULONG w;
    ULONG h;
    ULONG argb;
} GXP_GPU_RECT_REQ;

/* Output buffer receives count 32-bit little-endian ARGB pixels directly. */
typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG x;
    ULONG y;
    ULONG count;
} GXP_GPU_READ_REQ;

/* Followed immediately by word_count 32-bit little-endian G9Geometry words. */
typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG word_count;
} GXP_GPU_GEOMETRY_HDR;

/* Followed immediately by draw_count packed draw records, each encoded as
 * { ULONG op; ULONG words[9|19|22]; } for GXP_GPU_OP_DRAW/DRAW_EX/DRAW_FX.
 * Total trailing payload words are bounded to GXP_GPU_MAX_CHUNK_WORDS. */
typedef struct {
    GXP_GPU_REQ_HDR hdr;
    ULONG draw_count;
    ULONG batch_flags;
} GXP_GPU_DRAW_BATCH_HDR;

typedef char gxp_gpu_chk_u32[(sizeof(ULONG) == 4u) ? 1 : -1];
typedef char gxp_gpu_chk_hdr[(sizeof(GXP_GPU_REQ_HDR) == 16u) ? 1 : -1];
typedef char gxp_gpu_chk_probe[(sizeof(GXP_GPU_PROBE_RESP) == 32u) ? 1 : -1];
typedef char gxp_gpu_chk_open_req[(sizeof(GXP_GPU_OPEN_REQ) == 24u) ? 1 : -1];
typedef char gxp_gpu_chk_open_resp[(sizeof(GXP_GPU_OPEN_RESP) == 24u) ? 1 : -1];
typedef char gxp_gpu_chk_clear[(sizeof(GXP_GPU_CLEAR_REQ) == 20u) ? 1 : -1];
typedef char gxp_gpu_chk_zclear[(sizeof(GXP_GPU_Z_CLEAR_REQ) == 20u) ? 1 : -1];
typedef char gxp_gpu_chk_draw[(sizeof(GXP_GPU_DRAW_REQ) == 52u) ? 1 : -1];
typedef char gxp_gpu_chk_draw_ex[(sizeof(GXP_GPU_DRAW_EX_REQ) == 92u) ? 1 : -1];
typedef char gxp_gpu_chk_draw_fx[(sizeof(GXP_GPU_DRAW_FX_REQ) == 104u) ? 1 : -1];
typedef char gxp_gpu_chk_up_beg[(sizeof(GXP_GPU_UPLOAD_BEGIN_REQ) == 28u) ? 1 : -1];
typedef char gxp_gpu_chk_up_chk[(sizeof(GXP_GPU_UPLOAD_CHUNK_HDR) == 20u) ? 1 : -1];
typedef char gxp_gpu_chk_tex_in[(sizeof(GXP_GPU_TEXTURE_INLINE_HDR) == 24u) ? 1 : -1];
typedef char gxp_gpu_chk_rect[(sizeof(GXP_GPU_RECT_REQ) == 36u) ? 1 : -1];
typedef char gxp_gpu_chk_read[(sizeof(GXP_GPU_READ_REQ) == 28u) ? 1 : -1];
typedef char gxp_gpu_chk_geom[(sizeof(GXP_GPU_GEOMETRY_HDR) == 20u) ? 1 : -1];
typedef char gxp_gpu_chk_batch[(sizeof(GXP_GPU_DRAW_BATCH_HDR) == 24u) ? 1 : -1];

#endif /* GLASSXP_GPU_ABI_H */
