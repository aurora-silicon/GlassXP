/* RGB565 is a texture storage format. Keep the rendering and blit planes
 * XRGB8888 and translate at the DirectDraw memory boundary. */
static unsigned g9_unpack565(unsigned px)
{
    unsigned r=(px>>11)&31u, g=(px>>5)&63u, b=px&31u;
    return 0xff000000u | ((r*255u+15u)/31u << 16) |
           ((g*255u+31u)/63u << 8) | ((b*255u+15u)/31u);
}

static int g9_is565(const DDPIXELFORMAT *pf)
{
    return pf->dwFlags == DDPF_RGB && pf->dwRGBBitCount == 16u &&
        pf->dwRBitMask == 0xf800u && pf->dwGBitMask == 0x07e0u &&
        pf->dwBBitMask == 31u && !pf->dwRGBAlphaBitMask;
}
