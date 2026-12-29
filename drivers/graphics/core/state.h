/* A single surface per one-vCPU lab machine. Never alias VGA or guest RAM.
 * The live texture survives a failed upload and any number of image blits. */
typedef struct {
    unsigned depth[G9_MAX_W * G9_MAX_H];
    unsigned texture[G9_MAX_TEXELS];
    unsigned upload[G9_MAX_TEXELS];
} G9Planes;

/* Only the live surface needs scanout storage. The comparison backend
 * never owns, overwrites or supplies pixels to the displayed frame. */
typedef struct {
    G9Planes planes;
    unsigned front[G9_MAX_W * G9_MAX_H];
} G9Storage;

typedef struct {
    unsigned width, height, count, pending[G9_WORDS], status, cursor, visible;
    unsigned tw, th, levels;
    unsigned incoming_w, incoming_h, incoming_words, incoming_levels, received;
    unsigned long long shown_at;
    unsigned grouping, queued, failed, geometry_draws;
    unsigned commands[G9_GROUP_LIMIT * G9_WORDS];
    G9Planes *planes;
    unsigned *front;
    unsigned pixels[G9_MAX_W * G9_MAX_H];
} G9Surface;
