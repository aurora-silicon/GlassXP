/* Freestanding ARM64 reference backend. The host lab builds this exact code.
 * A 1/16-pixel grid, signed edge functions and the top-left rule make adjacent
 * triangles meet without cracks. Attributes interpolate in screen space. */
typedef struct { int x, y; unsigned color, z, u, t, weight, fog; } G9Point;
typedef long long G9Area;

static G9Area G9Edge(G9Point a, G9Point b, int x, int y)
{
    return (G9Area)(b.x - a.x) * (y - a.y) - (G9Area)(b.y - a.y) * (x - a.x);
}

static int G9Exclusive(G9Point a, G9Point b)
{
    return b.y > a.y || (b.y == a.y && b.x < a.x);
}

static unsigned G9Sample(int q, unsigned size, unsigned repeat)
{
    if (repeat) q = (q%1024 + 1024)%1024;
    if (q <= 0) return 0;
    if (q >= 1024) return size-1;
    return ((unsigned)q*size)/1024;
}

static int G9Tap(int pos, int size, unsigned repeat)
{
    if (repeat) return (pos % size + size) % size;
    return pos < 0 ? 0 : pos >= size ? size-1 : pos;
}

static unsigned G9Filter(const unsigned *image, unsigned width, unsigned height,
                         int u, int t, unsigned flags)
{
    if (!(flags & G9_LINEAR)) {
        unsigned tx = G9Sample(u, width, flags & 64u);
        unsigned ty = G9Sample(t, height, flags & 128u);
        return image[ty*width+tx];
    }
    int x = u*(int)width-512, y = t*(int)height-512;
    int ix = (x < 0 ? x-1023 : x)/1024, iy = (y < 0 ? y-1023 : y)/1024;
    unsigned fx = (unsigned)(x-ix*1024), fy = (unsigned)(y-iy*1024);
    unsigned sums[4] = {0,0,0,0}, result = 0;
    for (int j=0; j<2; ++j) for (int i=0; i<2; ++i) {
        unsigned at = G9Tap(iy+j, height, flags&128u)*width + G9Tap(ix+i, width, flags&64u);
        unsigned w = (i ? fx : 1024-fx)*(j ? fy : 1024-fy);
        unsigned sample = image[at];
        for (unsigned k=0; k<4; ++k) sums[k] += ((sample >> (8*k)) & 255u)*w;
    }
    for (unsigned k=0; k<4; ++k) result |= ((sums[k]+524288u)>>20) << (8*k);
    return result;
}

static int G9Raster(G9Surface *s)
{
    const unsigned *args=s->pending;
    unsigned flags=args[9];
    if (flags==G9_FILL_RECT || flags==G9_COPY_RECT) {
        for (unsigned y=0;y<args[3];++y)
            for (unsigned x=0;x<args[2];++x) {
                unsigned v=flags==G9_FILL_RECT ? args[4] : s->planes->upload[y*args[2]+x];
                s->pixels[(args[1]+y)*s->width+args[0]+x]=v|0xff000000u;
            }
        return 1;
    }
    G9Point v[3];
    int left = (int)s->width, top = (int)s->height, right = 0, bottom = 0;
    unsigned i;
    for (i = 0; i < 3; ++i) {
        const unsigned *p = &s->pending[3*i];
        int x, y;
        if (p[0] >= 2*G9_POINT_BIAS || p[1] >= 2*G9_POINT_BIAS) return 0;
        v[i].x = (int)p[0] - (int)G9_POINT_BIAS;
        v[i].y = (int)p[1] - (int)G9_POINT_BIAS;
        v[i].color = p[2];
        v[i].z=p[10]; v[i].u=p[11]; v[i].t=p[12];
        v[i].weight = flags & G9_PERSP ? args[21+i]&1023u : 1u;
        v[i].fog = (args[21+i]>>10)&255u;
        x = v[i].x / 16;
        y = v[i].y / 16;
        if (x < left) left = x;
        if (x + 1 > right) right = x + 1;
        if (y < top) top = y;
        if (y + 1 > bottom) bottom = y + 1;
    }
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int)s->width) right = (int)s->width;
    if (bottom > (int)s->height) bottom = (int)s->height;
    G9Area area = G9Edge(v[0], v[1], v[2].x, v[2].y);
    if (!area) return 1;
    if (area < 0) {
        G9Point temp = v[0];
        v[0] = v[1];
        v[1] = temp;
        area = -area;
    }
    int e0 = G9Exclusive(v[1],v[2]), e1 = G9Exclusive(v[2],v[0]), e2 = G9Exclusive(v[0],v[1]);
    for (int y = top; y < bottom; y++) {
        int py = y*16+8, px = left*16+8;
        G9Area a = G9Edge(v[1],v[2],px,py), b = G9Edge(v[2],v[0],px,py);
        for (int x = left; x < right; x++, a += 16*(v[1].y-v[2].y), b += 16*(v[2].y-v[0].y)) {
            G9Area c = area - a - b;
            if (a < e0 || b < e1 || c < e2) continue;
            unsigned at = (unsigned)y*s->width+(unsigned)x;
#define G9_INTERP(field) ((unsigned)((a*v[0].field + b*v[1].field + c*v[2].field + area/2)/area))
            unsigned z = 0;
            if (flags & 6u) {
                unsigned old = s->planes->depth[at];
                z = G9_INTERP(z);
                if (flags & 2u) {
                    unsigned accept = (z < old) ? !(flags & 0x02000000u) :
                                      (z > old) ? flags & 0x01000000u : flags & 16u;
                    if (!accept) continue;
                }
            }
            unsigned tex = 0xffffffffu;
            if (flags & 1u) {
                G9Area wa=a*v[0].weight, wb=b*v[1].weight, wc=c*v[2].weight;
                G9Area sum=wa+wb+wc;
                int u=(int)((wa*v[0].u+wb*v[1].u+wc*v[2].u+sum/2)/sum)-32768;
                int t=(int)((wa*v[0].t+wb*v[1].t+wc*v[2].t+sum/2)/sum)-32768;
                unsigned w=s->tw, h=s->th, mix=0;
                const unsigned *image=s->planes->texture;
                if (flags & G9_MIP_LINEAR) {
                    mix=G9_MIP_WEIGHT(args+21);
                    for (unsigned k=0; k<G9_MIP_LEVEL(args+21); ++k) {
                        image += w*h;
                        if (w>1) w/=2;
                        if (h>1) h/=2;
                    }
                }
                tex = G9Filter(image,w,h,u,t,flags);
                if (mix) {
                    unsigned next=G9Filter(image+w*h,w>1?w/2:1,h>1?h/2:1,u,t,flags);
                    unsigned result=0;
                    for (unsigned shift=0; shift<32; shift+=8) {
                        unsigned a0=(tex>>shift)&255u, a1=(next>>shift)&255u;
                        result |= ((a0*(256u-mix)+a1*mix+128u)>>8) << shift;
                    }
                    tex=result;
                }
            }
            unsigned fog = (flags & G9_FOG) ? G9_INTERP(fog) : 255u;
#undef G9_INTERP
            unsigned color = 0xff000000u, alpha=255;
            for (int shift=24; shift>=0; shift-=8) {
                G9Area val = a*((v[0].color >> shift)&255u) +
                             b*((v[1].color >> shift)&255u) +
                             c*((v[2].color >> shift)&255u);
                unsigned channel = (tex >> shift)&255u;
                if (!(flags & 32u)) channel=(channel*(unsigned)((val+area/2)/area)+127u)/255u;
                if (shift==24) alpha=channel;
                else {
                    if (flags & G9_FOG)
                        channel=(channel*fog+((args[21+shift/8]>>18)&255u)*(255-fog)+127)/255;
                    if (flags & 8u) {
                        unsigned prev=(s->pixels[at] >> shift)&255u;
                        if ((flags & 0x0c000000u) == 0x0c000000u) {
                            channel = (channel*prev+127u)/255u;
                        } else if (flags & 0x04000000u) {
                            channel += prev;
                            if (channel > 255u) channel = 255u;
                        } else if (flags & 0x08000000u) {
                            channel = ((255u-channel)*prev+127u)/255u;
                        } else {
                            channel=(alpha*channel+(255u-alpha)*prev+127u)/255u;
                        }
                    }
                    color |= channel << shift;
                }
            }
            if (flags & 0x800u) {
                unsigned ref = (flags >> 16) & 255u;
                unsigned bit = alpha < ref ? 1u : (alpha == ref ? 2u : 4u);
                if (!((flags >> 12) & bit)) continue;
            }
            if (flags & 4u) s->planes->depth[at] = z;
            s->pixels[at] = color;
        }
    }
    return 1;
}

#ifdef G9Raster
/* Shared by hardware and host validation. The shader gets its own depth
 * image. The independently updated reference never feeds back into it. */
typedef struct { G9Surface frame; G9Planes planes; } G9Check;
static int G9CompareCommand(G9Check *r, const G9Surface *s, const unsigned *cmd)
{
    G9Surface *d=&r->frame;
    d->planes=&r->planes;
    d->width=s->width;
    d->height=s->height;
    d->tw=s->tw;
    d->th=s->th;
    for (unsigned i=0;i<G9_WORDS;++i) d->pending[i]=cmd[i];
    for (unsigned i=0;i<s->width*s->height;++i) {
        d->pixels[i]=s->pixels[i];
        d->planes->depth[i]=s->planes->depth[i];
    }
    if (cmd[9] & 1u) {
        unsigned words = cmd[9] & G9_MIP_LINEAR ? G9ChainWords(s->tw,s->th,0) : s->tw*s->th;
        if (!words) return 0;
        for (unsigned i=0;i<words;++i) d->planes->texture[i]=s->planes->texture[i];
    }
    if (cmd[9]==G9_COPY_RECT)
        for (unsigned i=0;i<cmd[2]*cmd[3];++i)
            d->planes->upload[i]=s->planes->upload[i];
    return G9Raster(d);
}

static int G9CompareInput(G9Check *r, const G9Surface *s)
{
    return G9CompareCommand(r, s, s->pending);
}

#ifdef G9_CHECK_GROUPS
/* Initialize once from the live state. Replay the rest in order without
 * reading a pending command, which may already belong to the next group. */
static int G9CompareGroup(G9Check *r, const G9Surface *s, unsigned count)
{
    if (!count || count > G9_GROUP_LIMIT || !G9CompareCommand(r,s,s->commands))
        return 0;
    for (unsigned k=1; k<count; ++k) {
        for (unsigned i=0; i<G9_WORDS; ++i)
            r->frame.pending[i] = s->commands[k*G9_WORDS+i];
        if (!G9Raster(&r->frame)) return 0;
    }
    return 1;
}
#endif
#endif
