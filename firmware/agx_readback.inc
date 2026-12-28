// SPDX-License-Identifier: MIT
// BSP only, after completion and the existing system barrier. This applies
// only to the mapped Normal-NC color/depth allocation, never MMIO. The
// destination is cached CPU memory. Do not read outside the requested
// span, including odd-width surfaces and the last word of a depth plane.
typedef uint32_t GxpQuad __attribute__((vector_size(16), may_alias));
static void gxp_read_words(uint32_t *out, const volatile uint32_t *src, size_t n)
{
    while (n && ((uintptr_t)src & 15u)) {
        *out++ = *src++;
        --n;
    }
    while (n >= 16) {
        const volatile GxpQuad *q = (const volatile GxpQuad *)src;
        GxpQuad a = q[0], b = q[1], c = q[2], d = q[3];
        // The CPU pointer can be only four-byte aligned.
        __builtin_memcpy_inline(out, &a, 16);
        __builtin_memcpy_inline(out + 4, &b, 16);
        __builtin_memcpy_inline(out + 8, &c, 16);
        __builtin_memcpy_inline(out + 12, &d, 16);
        src += 16;
        out += 16;
        n -= 16;
    }
    while (n--) *out++ = *src++;
}
