/* Both buffers live in CPU-only reserved RAM. An optional CPU comparison
 * can veto readback, but it can never supply a displayed pixel. */
extern void g9_hw_cpu_write(unsigned command);
#define G9_CPU_WRITE(command) g9_hw_cpu_write(command)
extern unsigned g9_hw_adapter(void);
#define G9_ADAPTER_ID() g9_hw_adapter()
extern void *g9_hw_planes(unsigned size);
#define G9_STORAGE() ((G9Storage *)g9_hw_planes(sizeof(G9Storage)))
extern int g9_hw_draw(const unsigned *v, unsigned count, unsigned w, unsigned h,
                      unsigned *pixels, unsigned *depth, const unsigned *image,
                      const unsigned *reference, const unsigned *reference_z);
#ifdef G9_VERIFY_PIXELS
extern void *g9_hw_reference(unsigned size);
#endif
static int G9Raster(G9Surface *s)
{
    const unsigned *expected=0, *expected_z=0;
#ifdef G9_VERIFY_PIXELS
    G9Check *reference = g9_hw_reference(sizeof(*reference));
    if (!reference || !G9CompareInput(reference,s)) return 0;
    expected = reference->frame.pixels;
    expected_z = reference->planes.depth;
#endif
    return g9_hw_draw(s->pending,1,s->width,s->height,s->pixels,s->planes->depth,
                      s->pending[9]==G9_COPY_RECT ? s->planes->upload : s->planes->texture,
                      expected, expected_z);
}

/* The qualification build retains per-draw retirement and full comparisons. */
#if !defined(G9_VERIFY_PIXELS) || defined(G9_CHECK_GROUPS)
#define G9_GROUP_BACKEND 1
static int G9Group(G9Surface *s, unsigned count)
{
    const unsigned *expected=0, *expected_z=0;
#ifdef G9_CHECK_GROUPS
    G9Check *reference = g9_hw_reference(sizeof(*reference));
    if (!reference || !G9CompareGroup(reference,s,count)) return 0;
    expected = reference->frame.pixels;
    expected_z = reference->planes.depth;
#endif
    return g9_hw_draw(s->commands,count,s->width,s->height,s->pixels,s->planes->depth,
                      s->planes->texture,expected,expected_z);
}
#endif
