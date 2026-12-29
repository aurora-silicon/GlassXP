/* Neither query consumes a pixel or disturbs an in-progress command. */
#ifndef G9_REFRESH
#define G9_REFRESH() 60u
#endif
static unsigned G9Get(CSM_MACHINE *m, unsigned port)
{
    G9Surface *s = &m->G9;
    if (port == G9_ADAPTER) {
#ifdef G9_ADAPTER_ID
        return G9_ADAPTER_ID();
#else
        return G9_COMPARATOR;
#endif
    }
    if (port == G9_TIMING) {
        unsigned rate = G9_REFRESH();
        unsigned period = rate == 120 ? 8333333u : 16666667u;
        unsigned phase = (unsigned)(GetNowNs(m) % period);
        /* Same 1 ms pulse as VGA port 3da, followed by Q16 active scan. */
        return (rate << 24) | (phase < 1000000u ? 65536u :
            (unsigned)(((CSM_U64)(phase-1000000u)<<16)/(period-1000000u)));
    }
    if (port == G9_BASE) return G9_MAGIC;
    if (port == G9_STATUS) return s->status;
    if (port == G9_DATA && s->cursor < s->width*s->height)
        return s->pixels[s->cursor++];
    return 0;
}

/* The EFI build allocates auxiliary planes in CPU-only reserved RAM. */
/* CPU writes invalidate the corresponding copy on a retaining backend.
 * All other backends consume the CPU arrays on every draw. */
#ifndef G9_CPU_WRITE
#define G9_CPU_WRITE(command) ((void)0)
#endif
#ifndef G9_STORAGE
static G9Storage G9HostStorage;
#define G9_STORAGE() (&G9HostStorage)
#endif

#ifdef G9_GROUP_BACKEND
/* The queue contains validated, canonical commands, never guest addresses.
 * The live texture is immutable until the next BIND fence. */
static int G9Drain(G9Surface *s)
{
    if (s->failed) return 0;
    if (s->queued) {
        unsigned count = s->queued;
        s->queued = 0;
        if (!G9Group(s, count)) {
            s->failed = 1;
            return 0;
        }
    }
    return 1;
}

static int G9Queue(G9Surface *s)
{
    if (s->queued && s->commands[9] != s->pending[9] && !G9Drain(s)) return 0;
    for (unsigned i=0; i<G9_WORDS; ++i)
        s->commands[s->queued*G9_WORDS+i] = s->pending[i];
    ++s->queued;
    return s->queued < G9_GROUP_LIMIT || G9Drain(s);
}

#ifdef G9_REP_STREAM
#include "geometry_engine.h"
#endif
#endif

static void G9Put(CSM_MACHINE *m, unsigned port, unsigned val)
{
    G9Surface *s = &m->G9;
    unsigned *p = s->pending;
    unsigned incoming = s->incoming_words, levels = s->incoming_levels;
    if (port == G9_DATA) {
        if (s->received < incoming) s->planes->upload[s->received++] = val;
        else if (s->count < G9_WORDS) p[s->count++] = val;
        else s->count = G9_WORDS+1; /* poison until next doorbell */
        return;
    }
    if (port != G9_BASE) return;
    unsigned n = s->count, iw = s->incoming_w, ih = s->incoming_h;
    s->incoming_words = s->incoming_levels = 0;
    s->count = s->status = s->incoming_w = s->incoming_h = 0;
    s->cursor = s->width * s->height;
#ifdef G9_GROUP_BACKEND
    if (s->grouping && val != G9_DRAW && val != G9_DRAW_EX && val != G9_DRAW_FX &&
        val != G9_UPLOAD_GEOMETRY && val != G9_DRAW_GEOMETRY) {
        if (!G9Drain(s) && val != G9_CLOSE) return;
    }
    if (s->failed && val != G9_CLOSE) return;
#endif
    if (val == G9_CLOSE) {
        G9_CPU_WRITE(G9_CLOSE);
        s->status = !s->failed;
        s->grouping = s->queued = s->failed = 0;
        s->width = s->height = s->visible = s->tw = s->th = s->levels = s->received = 0;
        m->Vga.Dirty = CSM_TRUE;
        return;
    }
    /* A geometry stream is the only upload with zero image width. Keep
     * the two protocols disjoint even for partial or malformed records. */
    if (s->received != incoming ||
        (incoming && (iw ? (val != G9_BIND && val != G9_RECT) : val != G9_DRAW_GEOMETRY))) {
        s->received = 0;
        return;
    }
    s->received = 0;
    if (val == G9_OPEN && n == 2 && p[0] && p[0] <= G9_MAX_W && p[1] && p[1] <= G9_MAX_H) {
        /* Never replace the planes of a live surface. A failed GPU session
         * cannot allocate new planes, and a second OPEN must not leave
         * nonzero dimensions paired with a null depth buffer. */
        if (s->width) return;
        G9Storage *storage = G9_STORAGE();
        if (!storage) return;
        s->planes = &storage->planes;
        s->front = storage->front;
        s->width = p[0];
        s->height = p[1];
        s->visible = s->tw = s->th = 0;
        s->cursor = s->width*s->height;
        CsmZeroMem(s->pixels, s->cursor*sizeof(unsigned));
        for (unsigned i=0; i<s->cursor; ++i) s->planes->depth[i]=65535u;
        m->Vga.Dirty = CSM_TRUE;
        s->status = 1;
        return;
    }
    if (!s->width) return;
    switch (val) {
#ifdef G9_REP_STREAM
#ifdef G9_GROUP_BACKEND
    case G9_ENABLE_GROUPS:
        if (!n && m->NumVcpus == 1u) {
            s->grouping = 1;
            s->status = G9_GROUP_V1;
        }
        return;
    case G9_QUERY_GEOMETRY:
        if (!n && s->grouping) s->status = G9_GEOMETRY_V1;
        return;
    case G9_UPLOAD_GEOMETRY:
        if (!s->grouping || n != 1 || p[0] < G9_GEOMETRY_WORDS(1) - G9_LIGHT_WORDS ||
            p[0] > G9_GEOMETRY_WORDS(G9_MAX_VERTICES) || p[0] > G9_MAX_TEXELS) return;
        s->incoming_words = p[0];
        break;
    case G9_DRAW_GEOMETRY:
        if (n || !s->grouping || !incoming || iw || !G9DrawGeometry(m,incoming)) return;
        break;
    case G9_DRAIN:
        if (!n && s->grouping) s->status = 1;
        return;
#endif
    case G9_QUERY_STREAM:
        if (!n && m->NumVcpus == 1u) s->status = G9_STREAM_V1;
        return;
#endif
    case G9_CLEAR:
        if (n != 1) return;
        G9_CPU_WRITE(G9_CLEAR);
        for (unsigned i = 0; i < s->width*s->height; ++i) s->pixels[i] = p[0] | 0xff000000u;
        break;
    case G9_Z_CLEAR:
        if (n != 1 || p[0] > 65535u) return;
        G9_CPU_WRITE(G9_Z_CLEAR);
        for (unsigned i=0; i<s->width*s->height; ++i) s->planes->depth[i]=p[0];
        break;
    case G9_QUERY_CHAIN:
        if (!n) s->status = G9_CHAIN_V1;
        return;
    case G9_UPLOAD_CHAIN:
    case G9_UPLOAD:
        if (n != 2 || !G9_FITS_IMAGE(p[0],p[1])) return;
        s->incoming_words = val == G9_UPLOAD_CHAIN ?
            G9ChainWords(p[0],p[1],&s->incoming_levels) : p[0]*p[1];
        if (!s->incoming_words) return;
        s->incoming_w=p[0];
        s->incoming_h=p[1];
        break;
    case G9_BIND:
        if (n || !incoming) return;
        G9_CPU_WRITE(G9_BIND);
        for (unsigned i=0; i<incoming; ++i) s->planes->texture[i]=s->planes->upload[i];
        s->levels=levels;
        s->tw=iw;
        s->th=ih;
        break;
    case G9_RECT:
        if (levels || n != 6 || !p[2] || !p[3] || p[2]>s->width || p[3]>s->height ||
            p[0]>s->width-p[2] || p[1]>s->height-p[3]) return;
        if (p[5]==G9_COPY_RECT) {
            if (iw!=p[2] || ih!=p[3] || iw>G9_TILE || ih>G9_TILE) return;
        } else if (p[5]!=G9_FILL_RECT || incoming) return;
        p[9]=p[5];
        if (!G9Raster(s)) {
#ifdef G9_GROUP_BACKEND
            if (s->grouping) s->failed = 1;
#endif
            return;
        }
        break;
    case G9_DRAW:
    case G9_DRAW_EX:
    case G9_DRAW_FX:
        if (val==G9_DRAW) {
            if (n!=9) return;
            CsmZeroMem(p+9,(G9_WORDS-9)*sizeof(unsigned));
        } else {
            if (val == G9_DRAW_FX) {
                if (n != 22 || !(p[9] & G9_EFFECTS)) return;
                if ((p[9] & G9_MIP_LINEAR) && !G9_VALID_MIP(p+19,s->levels)) return;
                for (int k = 2; k >= 0; --k) {
                    if (!G9_VALID_FX(p[9], p[19+k])) return;
                    p[21+k] = p[19+k];
                }
            } else {
                if (n != 19 || (p[9] & G9_EFFECTS)) return;
                p[21] = p[22] = p[23] = 0;
            }
            if (!G9_VALID_DRAW_FLAGS(p[9]) || ((p[9]&1u) ? !s->tw : (p[9]&224u)!=0)) return;
            for (unsigned i=10; i<19; i+=3)
                if (p[i]>65535u || p[i+1]>65536u || p[i+2]>65536u) return;
            p[19]=s->tw;
            p[20]=s->th;
        }
        for (unsigned i=0; i<9; i+=3)
            if (p[i]>=2*G9_POINT_BIAS || p[i+1]>=2*G9_POINT_BIAS) return;
#ifdef G9_GROUP_BACKEND
        if (s->grouping) {
            if (!G9Queue(s)) return;
            break;
        }
#endif
        if (!G9Raster(s)) {
#ifdef G9_GROUP_BACKEND
            if (s->grouping) s->failed = 1;
#endif
            return;
        }
        break;
    case G9_READ:
        if (n != 2 || p[0] >= s->width || p[1] >= s->height) return;
        G9_CPU_WRITE(G9_READ);
        s->cursor = p[1]*s->width+p[0];
        break;
    case G9_SHOW:
        if (n || !m->Host.PresentFb || !m->Host.GetTicksNs) return;
        G9_CPU_WRITE(G9_SHOW);
        /* Flip returns before the next video tick. A clear or the next
         * draw must not change the submitted image. On this one-vCPU
         * interface a later SHOW can supersede a pending complete frame. */
        for (unsigned i=0; i<s->width*s->height; ++i) s->front[i]=s->pixels[i];
        s->shown_at = m->Host.GetTicksNs(m->Host.Ctx);
        s->visible = 1;
        m->Vga.Dirty = CSM_TRUE;
        break;
    default: return;
    }
    s->status = 1;
}

/* A stopped client cannot leave VGA hidden. Show only on the normal video
 * tick, outside I/O dispatch. A new frame renews a two second lease. */
static int G9Present(CSM_MACHINE *m)
{
    G9Surface *s = &m->G9;
    if (!s->visible) return 0;
    if (m->Host.GetTicksNs(m->Host.Ctx) - s->shown_at >= 2000000000ULL) {
        s->visible = 0;
        m->Vga.Dirty = CSM_TRUE;
        return 0;
    }
    if (s->visible == 1) {
        m->Host.PresentFb(m->Host.Ctx, s->front, s->width, s->height, s->width);
        s->visible = 2;
    }
    return 1;
}
