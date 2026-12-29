/* SPDX-License-Identifier: MIT */
/*
 * Optional freestanding C memory primitives compiled with -ffunction-sections
 * into g9_agx_libc_compat.obj.
 *
 * Omitted from G9AgxG15c.lib so EDK II / Project Mu builds that already link
 * memcpy/memmove/memset/memcmp do not hit duplicate-symbol conflicts; included
 * in G9AgxG15cStandalone.lib and in the /nodefaultlib ARM64 EFI closed-link
 * verification probe.
 */

#include <stddef.h>
#include <stdint.h>

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;

    for (i = 0u; i < n; i++)
        d[i] = s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;

    if (d == s || n == 0u)
        return dst;
    if (d < s || d >= s + n) {
        for (i = 0u; i < n; i++)
            d[i] = s[i];
    } else {
        for (i = n; i > 0u; i--)
            d[i - 1u] = s[i - 1u];
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    unsigned char v = (unsigned char)c;
    size_t i;

    for (i = 0u; i < n; i++)
        d[i] = v;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    size_t i;

    for (i = 0u; i < n; i++) {
        if (pa[i] != pb[i])
            return (int)pa[i] - (int)pb[i];
    }
    return 0;
}
