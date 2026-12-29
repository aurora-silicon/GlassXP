/* SPDX-License-Identifier: MIT */
/*
 * Optional freestanding C string/memory primitives compiled with
 * -ffunction-sections into g9_libc_compat.obj.
 *
 * Kept separate from g9_bcm_runtime.obj so host Mu UEFI builds that already
 * provide memcpy/memset/etc. can omit this object without duplicate-symbol
 * conflicts, while builds lacking them (or lacking strchr/strstr/strncmp)
 * can link it directly.
 */

#include <stddef.h>
#include <stdint.h>

void *
memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;

    for (i = 0; i < n; i++)
        d[i] = s[i];
    return dst;
}

void *
memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;

    if (d == s || n == 0)
        return dst;
    if (d < s || d >= s + n) {
        for (i = 0; i < n; i++)
            d[i] = s[i];
    } else {
        for (i = n; i > 0; i--)
            d[i - 1] = s[i - 1];
    }
    return dst;
}

void *
memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    unsigned char v = (unsigned char)c;
    size_t i;

    for (i = 0; i < n; i++)
        d[i] = v;
    return dst;
}

int
memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    size_t i;

    for (i = 0; i < n; i++) {
        if (pa[i] != pb[i])
            return (int)pa[i] - (int)pb[i];
    }
    return 0;
}

size_t
strlen(const char *s)
{
    size_t n = 0;

    while (s[n] != '\0')
        n++;
    return n;
}

int
strcmp(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int
strncmp(const char *a, const char *b, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca != cb)
            return (int)ca - (int)cb;
        if (ca == '\0')
            return 0;
    }
    return 0;
}

char *
strchr(const char *s, int c)
{
    char target = (char)c;

    for (;;) {
        if (*s == target)
            return (char *)s;
        if (*s == '\0')
            return NULL;
        s++;
    }
}

char *
strstr(const char *haystack, const char *needle)
{
    size_t i;

    if (needle[0] == '\0')
        return (char *)haystack;
    for (; *haystack != '\0'; haystack++) {
        if (*haystack != needle[0])
            continue;
        for (i = 1; needle[i] != '\0' && haystack[i] == needle[i]; i++)
            ;
        if (needle[i] == '\0')
            return (char *)haystack;
    }
    return NULL;
}
