/* SPDX-License-Identifier: MIT */
/*
 * Minimal freestanding runtime adapter for MIT Glass AppleBcmWifiHardware.c
 * on ARM64 Mu UEFI (single-thread polled, no Linux, no Windows host).
 *
 * Bridges Windows NT/WDF/BCrypt/DART primitives to the caller-provided g9_*
 * and g9_dma_* platform functions while preserving all PCI safety guards,
 * DART translation validation, fail-safe leak-on-unmap-failure semantics,
 * and cryptographic firmware-seed enforcement.
 */

#include "AppleBcmWifi.h"
#include "bcrypt.h"
#include "ntstrsafe.h"

/* ==========================================================================
 * Internal freestanding byte helpers (avoid implicit libc dependencies)
 * ========================================================================== */

static void
g9_rt_zero(void *dst, SIZE_T len)
{
    unsigned char *p = (unsigned char *)dst;
    SIZE_T i;

    for (i = 0; i < len; i++)
        p[i] = 0;
}

static void
g9_rt_copy(void *dst, const void *src, SIZE_T len)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    SIZE_T i;

    if (d == s || len == 0)
        return;
    if (d < s || d >= s + len) {
        for (i = 0; i < len; i++)
            d[i] = s[i];
    } else {
        for (i = len; i > 0; i--)
            d[i - 1] = s[i - 1];
    }
}

static BOOLEAN
g9_rt_equal(const void *a, const void *b, SIZE_T len)
{
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    SIZE_T i;

    for (i = 0; i < len; i++) {
        if (pa[i] != pb[i])
            return FALSE;
    }
    return TRUE;
}

static void
g9_rt_delay_u64_us(uint64_t us)
{
    while (us > 0ULL) {
        unsigned chunk = us > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (unsigned)us;
        g9_delay_us(chunk);
        us -= (uint64_t)chunk;
    }
}

/* ==========================================================================
 * Bounded freestanding printf formatter supporting Windows kernel specifiers
 * (%Iu, %Ix, %Id, %ws, %.Ns, %08lx, %llx, %p, %c, %s, %%)
 * ========================================================================== */

struct g9_fmt_buf {
    char *out;
    SIZE_T cap;
    SIZE_T len;
    BOOLEAN overflow;
};

static void
g9_fmt_putc(struct g9_fmt_buf *b, char ch)
{
    if (b->cap == 0) {
        b->overflow = TRUE;
        return;
    }
    if (b->len + 1u < b->cap) {
        b->out[b->len++] = ch;
    } else {
        b->overflow = TRUE;
    }
}

static void
g9_fmt_pad(struct g9_fmt_buf *b, char pad, SIZE_T count)
{
    while (count > 0) {
        g9_fmt_putc(b, pad);
        count--;
    }
}

static void
g9_fmt_uint(struct g9_fmt_buf *b,
            uint64_t val,
            unsigned base,
            BOOLEAN upper,
            BOOLEAN negative,
            BOOLEAN plus_sign,
            BOOLEAN space_sign,
            BOOLEAN alt_form,
            BOOLEAN left_align,
            BOOLEAN zero_pad,
            SIZE_T width)
{
    static const char lower_digits[] = "0123456789abcdef";
    static const char upper_digits[] = "0123456789ABCDEF";
    const char *digits = upper ? upper_digits : lower_digits;
    char tmp[32];
    SIZE_T ndigits = 0;
    char prefix[3];
    SIZE_T nprefix = 0;
    SIZE_T total;
    SIZE_T pad_len;

    if (negative) {
        prefix[nprefix++] = '-';
    } else if (plus_sign) {
        prefix[nprefix++] = '+';
    } else if (space_sign) {
        prefix[nprefix++] = ' ';
    }

    if (alt_form && val != 0) {
        if (base == 16u) {
            prefix[nprefix++] = '0';
            prefix[nprefix++] = upper ? 'X' : 'x';
        } else if (base == 8u) {
            prefix[nprefix++] = '0';
        }
    }

    if (val == 0) {
        tmp[ndigits++] = '0';
    } else {
        while (val != 0 && ndigits < sizeof(tmp)) {
            tmp[ndigits++] = digits[val % base];
            val /= base;
        }
    }

    total = nprefix + ndigits;
    pad_len = width > total ? width - total : 0;

    if (!left_align && !zero_pad)
        g9_fmt_pad(b, ' ', pad_len);
    for (SIZE_T i = 0; i < nprefix; i++)
        g9_fmt_putc(b, prefix[i]);
    if (!left_align && zero_pad)
        g9_fmt_pad(b, '0', pad_len);
    while (ndigits > 0)
        g9_fmt_putc(b, tmp[--ndigits]);
    if (left_align)
        g9_fmt_pad(b, ' ', pad_len);
}

static SIZE_T
g9_rt_vsnprintf(char *out, SIZE_T cap, const char *fmt, va_list ap,
                BOOLEAN *overflow_out)
{
    struct g9_fmt_buf b;
    const char *p = fmt;

    b.out = out;
    b.cap = cap;
    b.len = 0;
    b.overflow = FALSE;

    if (out == NULL || cap == 0 || fmt == NULL) {
        if (overflow_out != NULL)
            *overflow_out = TRUE;
        return 0;
    }

    while (*p != '\0') {
        BOOLEAN left_align = FALSE;
        BOOLEAN plus_sign = FALSE;
        BOOLEAN space_sign = FALSE;
        BOOLEAN zero_pad = FALSE;
        BOOLEAN alt_form = FALSE;
        BOOLEAN has_prec = FALSE;
        SIZE_T width = 0;
        SIZE_T prec = 0;
        enum {
            LEN_NONE = 0,
            LEN_HH,
            LEN_H,
            LEN_L,
            LEN_LL,
            LEN_Z,
            LEN_W
        } len_mod = LEN_NONE;
        char spec;

        if (*p != '%') {
            g9_fmt_putc(&b, *p++);
            continue;
        }
        p++;
        if (*p == '%') {
            g9_fmt_putc(&b, '%');
            p++;
            continue;
        }

        /* Flags */
        for (;;) {
            if (*p == '-') {
                left_align = TRUE;
                p++;
            } else if (*p == '+') {
                plus_sign = TRUE;
                p++;
            } else if (*p == ' ') {
                space_sign = TRUE;
                p++;
            } else if (*p == '0') {
                zero_pad = TRUE;
                p++;
            } else if (*p == '#') {
                alt_form = TRUE;
                p++;
            } else {
                break;
            }
        }

        /* Width */
        if (*p == '*') {
            int w = va_arg(ap, int);
            if (w < 0) {
                left_align = TRUE;
                width = (SIZE_T)(-(int64_t)w);
            } else {
                width = (SIZE_T)w;
            }
            p++;
        } else {
            while (*p >= '0' && *p <= '9') {
                width = width * 10u + (SIZE_T)(*p - '0');
                p++;
            }
        }

        /* Precision */
        if (*p == '.') {
            has_prec = TRUE;
            p++;
            if (*p == '*') {
                int pr = va_arg(ap, int);
                prec = pr < 0 ? 0u : (SIZE_T)pr;
                p++;
            } else {
                while (*p >= '0' && *p <= '9') {
                    prec = prec * 10u + (SIZE_T)(*p - '0');
                    p++;
                }
            }
        }

        /* Length modifiers */
        if (*p == 'h') {
            p++;
            if (*p == 'h') {
                len_mod = LEN_HH;
                p++;
            } else {
                len_mod = LEN_H;
            }
        } else if (*p == 'l') {
            p++;
            if (*p == 'l') {
                len_mod = LEN_LL;
                p++;
            } else {
                len_mod = LEN_L;
            }
        } else if (*p == 'z' || *p == 't') {
            len_mod = LEN_Z;
            p++;
        } else if (*p == 'I') {
            p++;
            if (p[0] == '6' && p[1] == '4') {
                len_mod = LEN_LL;
                p += 2;
            } else if (p[0] == '3' && p[1] == '2') {
                len_mod = LEN_NONE;
                p += 2;
            } else {
                len_mod = LEN_Z;
            }
        } else if (*p == 'w') {
            len_mod = LEN_W;
            p++;
        }

        spec = *p;
        if (spec == '\0')
            break;
        p++;

        switch (spec) {
        case 'd':
        case 'i': {
            int64_t sv;
            uint64_t uv;
            BOOLEAN neg = FALSE;

            if (len_mod == LEN_LL)
                sv = (int64_t)va_arg(ap, long long);
            else if (len_mod == LEN_L)
                sv = (int64_t)va_arg(ap, long);
            else if (len_mod == LEN_Z)
                sv = (int64_t)va_arg(ap, ptrdiff_t);
            else if (len_mod == LEN_H)
                sv = (int64_t)(short)va_arg(ap, int);
            else if (len_mod == LEN_HH)
                sv = (int64_t)(signed char)va_arg(ap, int);
            else
                sv = (int64_t)va_arg(ap, int);

            if (sv < 0) {
                neg = TRUE;
                uv = (uint64_t)(-(sv + 1)) + 1ULL;
            } else {
                uv = (uint64_t)sv;
            }
            g9_fmt_uint(&b, uv, 10u, FALSE, neg, plus_sign, space_sign,
                        FALSE, left_align, zero_pad, width);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            uint64_t uv;
            unsigned base = (spec == 'u') ? 10u : (spec == 'o' ? 8u : 16u);
            BOOLEAN upper = (spec == 'X');

            if (len_mod == LEN_LL)
                uv = (uint64_t)va_arg(ap, unsigned long long);
            else if (len_mod == LEN_L)
                uv = (uint64_t)va_arg(ap, unsigned long);
            else if (len_mod == LEN_Z)
                uv = (uint64_t)va_arg(ap, size_t);
            else if (len_mod == LEN_H)
                uv = (uint64_t)(unsigned short)va_arg(ap, unsigned int);
            else if (len_mod == LEN_HH)
                uv = (uint64_t)(unsigned char)va_arg(ap, unsigned int);
            else
                uv = (uint64_t)va_arg(ap, unsigned int);

            g9_fmt_uint(&b, uv, base, upper, FALSE, FALSE, FALSE,
                        alt_form, left_align, zero_pad, width);
            break;
        }
        case 'p': {
            uintptr_t pv = (uintptr_t)va_arg(ap, void *);
            g9_fmt_putc(&b, '0');
            g9_fmt_putc(&b, 'x');
            g9_fmt_uint(&b, (uint64_t)pv, 16u, FALSE, FALSE, FALSE, FALSE,
                        FALSE, FALSE, TRUE, sizeof(void *) * 2u);
            break;
        }
        case 'c': {
            int ch = va_arg(ap, int);
            SIZE_T pad_len = width > 1u ? width - 1u : 0u;
            if (!left_align)
                g9_fmt_pad(&b, ' ', pad_len);
            g9_fmt_putc(&b, (char)ch);
            if (left_align)
                g9_fmt_pad(&b, ' ', pad_len);
            break;
        }
        case 's': {
            if (len_mod == LEN_W || len_mod == LEN_L) {
                const WCHAR *ws = va_arg(ap, const WCHAR *);
                SIZE_T slen = 0;
                SIZE_T pad_len;

                if (ws == NULL) {
                    static const WCHAR null_ws[] = { '(', 'n', 'u', 'l', 'l', ')', 0 };
                    ws = null_ws;
                }
                while (ws[slen] != 0 && (!has_prec || slen < prec))
                    slen++;
                pad_len = width > slen ? width - slen : 0u;
                if (!left_align)
                    g9_fmt_pad(&b, ' ', pad_len);
                for (SIZE_T i = 0; i < slen; i++) {
                    WCHAR wc = ws[i];
                    char ch = (wc >= 0x20u && wc <= 0x7eu) ? (char)wc : '?';
                    g9_fmt_putc(&b, ch);
                }
                if (left_align)
                    g9_fmt_pad(&b, ' ', pad_len);
            } else {
                const char *s = va_arg(ap, const char *);
                SIZE_T slen = 0;
                SIZE_T pad_len;

                if (s == NULL)
                    s = "(null)";
                while (s[slen] != '\0' && (!has_prec || slen < prec))
                    slen++;
                pad_len = width > slen ? width - slen : 0u;
                if (!left_align)
                    g9_fmt_pad(&b, ' ', pad_len);
                for (SIZE_T i = 0; i < slen; i++)
                    g9_fmt_putc(&b, s[i]);
                if (left_align)
                    g9_fmt_pad(&b, ' ', pad_len);
            }
            break;
        }
        default:
            g9_fmt_putc(&b, '%');
            g9_fmt_putc(&b, spec);
            break;
        }
    }

    b.out[b.len] = '\0';
    if (overflow_out != NULL)
        *overflow_out = b.overflow;
    return b.len;
}

ULONG
DbgPrintEx(ULONG ComponentId, ULONG Level, PCSTR Format, ...)
{
    char buf[512];
    va_list ap;

    UNREFERENCED_PARAMETER(ComponentId);
    UNREFERENCED_PARAMETER(Level);
    if (Format == NULL)
        return 0;

    va_start(ap, Format);
    (void)g9_rt_vsnprintf(buf, sizeof(buf), Format, ap, NULL);
    va_end(ap);

    g9_log("%s", buf);
    return 0;
}

NTSTATUS
RtlStringCbLengthA(PCSTR psz, SIZE_T cbMax, SIZE_T *pcbLength)
{
    SIZE_T i;

    if (pcbLength != NULL)
        *pcbLength = 0;
    if (psz == NULL || cbMax == 0)
        return STATUS_INVALID_PARAMETER;
    for (i = 0; i < cbMax; i++) {
        if (psz[i] == '\0') {
            if (pcbLength != NULL)
                *pcbLength = i;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

NTSTATUS
RtlStringCbPrintfA(PCHAR pszDest, SIZE_T cbDest, PCSTR pszFormat, ...)
{
    BOOLEAN overflow = FALSE;
    va_list ap;

    if (pszDest == NULL || cbDest == 0 || pszFormat == NULL)
        return STATUS_INVALID_PARAMETER;
    va_start(ap, pszFormat);
    (void)g9_rt_vsnprintf(pszDest, cbDest, pszFormat, ap, &overflow);
    va_end(ap);
    return overflow ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

/* ==========================================================================
 * Rtl memory & string primitives
 * ========================================================================== */

VOID
RtlZeroMemory(PVOID Destination, SIZE_T Length)
{
    if (Destination != NULL && Length != 0)
        g9_rt_zero(Destination, Length);
}

VOID
RtlCopyMemory(PVOID Destination, CONST VOID *Source, SIZE_T Length)
{
    if (Destination != NULL && Source != NULL && Length != 0)
        g9_rt_copy(Destination, Source, Length);
}

BOOLEAN
RtlEqualMemory(CONST VOID *Source1, CONST VOID *Source2, SIZE_T Length)
{
    if (Length == 0)
        return TRUE;
    if (Source1 == NULL || Source2 == NULL)
        return FALSE;
    return g9_rt_equal(Source1, Source2, Length);
}

PVOID
RtlSecureZeroMemory(PVOID ptr, SIZE_T cnt)
{
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    SIZE_T i;

    if (p == NULL)
        return NULL;
    for (i = 0; i < cnt; i++)
        p[i] = 0;
    __asm__ volatile("" ::: "memory");
    return ptr;
}

VOID
RtlInitUnicodeString(PUNICODE_STRING DestinationString, PCWSTR SourceString)
{
    SIZE_T chars = 0;

    if (DestinationString == NULL)
        return;
    if (SourceString == NULL) {
        DestinationString->Length = 0;
        DestinationString->MaximumLength = 0;
        DestinationString->Buffer = NULL;
        return;
    }
    while (SourceString[chars] != 0 && chars < 0x7ffeu)
        chars++;
    DestinationString->Length = (USHORT)(chars * sizeof(WCHAR));
    DestinationString->MaximumLength = (USHORT)((chars + 1u) * sizeof(WCHAR));
    DestinationString->Buffer = (PWSTR)SourceString;
}

/* ==========================================================================
 * Pool allocator (ExAllocatePool2 enforces mandatory zero-initialization)
 * ========================================================================== */

PVOID
ExAllocatePool2(ULONG64 Flags, SIZE_T NumberOfBytes, ULONG Tag)
{
    PVOID p;

    UNREFERENCED_PARAMETER(Tag);
    if (NumberOfBytes == 0)
        return NULL;
    /* Fail closed on unknown pool flags. */
    if ((Flags & POOL_FLAG_NON_PAGED) == 0 ||
        (Flags & ~POOL_FLAG_NON_PAGED) != 0)
        return NULL;

    p = g9_alloc((unsigned long long)NumberOfBytes);
    if (p != NULL)
        g9_rt_zero(p, NumberOfBytes);
    return p;
}

VOID
ExFreePoolWithTag(PVOID P, ULONG Tag)
{
    UNREFERENCED_PARAMETER(Tag);
    if (P != NULL)
        g9_free(P);
}

/* ==========================================================================
 * Cryptographic RNG (strict fail-closed bridge to g9_random)
 * ========================================================================== */

NTSTATUS
BCryptGenRandom(BCRYPT_ALG_HANDLE hAlgorithm,
                PUCHAR pbBuffer,
                ULONG cbBuffer,
                ULONG dwFlags)
{
    int ok;

    if (hAlgorithm != NULL || pbBuffer == NULL || cbBuffer == 0 ||
        dwFlags != BCRYPT_USE_SYSTEM_PREFERRED_RNG)
        return STATUS_INVALID_PARAMETER;

    ok = g9_random(pbBuffer, (unsigned)cbBuffer);
    if (ok != 1) {
        RtlSecureZeroMemory(pbBuffer, (SIZE_T)cbBuffer);
        return STATUS_DEVICE_NOT_READY;
    }
    return STATUS_SUCCESS;
}

/* ==========================================================================
 * Time & delay primitives
 * ========================================================================== */

VOID
KeStallExecutionProcessor(ULONG MicroSeconds)
{
    if (MicroSeconds != 0)
        g9_delay_us((unsigned)MicroSeconds);
}

NTSTATUS
KeDelayExecutionThread(KPROCESSOR_MODE WaitMode,
                       BOOLEAN Alertable,
                       PLARGE_INTEGER Interval)
{
    uint64_t ticks100ns;
    uint64_t us;

    UNREFERENCED_PARAMETER(WaitMode);
    UNREFERENCED_PARAMETER(Alertable);

    if (Interval == NULL)
        return STATUS_INVALID_PARAMETER;
    if (Interval->QuadPart == 0)
        return STATUS_SUCCESS;
    if (Interval->QuadPart > 0) {
        /* Absolute NT system time is unsupported in freestanding UEFI. */
        return STATUS_NOT_SUPPORTED;
    }

    ticks100ns = (uint64_t)(-(Interval->QuadPart + 1LL)) + 1ULL;
    us = (ticks100ns + 9ULL) / 10ULL;
    g9_rt_delay_u64_us(us);
    return STATUS_SUCCESS;
}

ULONG64
KeQueryInterruptTime(VOID)
{
    return (ULONG64)g9_time_us() * 10ULL;
}

LARGE_INTEGER
KeQueryPerformanceCounter(PLARGE_INTEGER PerformanceFrequency)
{
    LARGE_INTEGER now;

    if (PerformanceFrequency != NULL)
        PerformanceFrequency->QuadPart = 1000000LL;
    now.QuadPart = (LONGLONG)g9_time_us();
    return now;
}

/* ==========================================================================
 * Single-thread polled IRQL, SpinLock, Event, Mutex, and Rundown protection
 * ========================================================================== */

static KIRQL g_g9_current_irql = PASSIVE_LEVEL;

KIRQL
KeGetCurrentIrql(VOID)
{
    return g_g9_current_irql;
}

PVOID
PsGetCurrentThread(VOID)
{
    return (PVOID)(ULONG_PTR)1;
}

VOID
KeInitializeSpinLock(PKSPIN_LOCK SpinLock)
{
    if (SpinLock != NULL)
        *SpinLock = 0;
}

VOID
KeAcquireSpinLock(PKSPIN_LOCK SpinLock, PKIRQL OldIrql)
{
    if (OldIrql != NULL)
        *OldIrql = g_g9_current_irql;
    g_g9_current_irql = DISPATCH_LEVEL;
    if (SpinLock != NULL)
        *SpinLock = 1;
}

VOID
KeReleaseSpinLock(PKSPIN_LOCK SpinLock, KIRQL NewIrql)
{
    if (SpinLock != NULL)
        *SpinLock = 0;
    g_g9_current_irql = NewIrql;
}

VOID
KeInitializeEvent(PKEVENT Event, EVENT_TYPE Type, BOOLEAN State)
{
    if (Event == NULL)
        return;
    Event->Header.Type = (Type == SynchronizationEvent)
                             ? G9_DISP_TYPE_EVENT_SYNC
                             : G9_DISP_TYPE_EVENT_NOTIFICATION;
    Event->Header.Reserved[0] = 0;
    Event->Header.Reserved[1] = 0;
    Event->Header.Reserved[2] = 0;
    Event->Header.SignalState = State ? 1 : 0;
}

LONG
KeSetEvent(PKEVENT Event, LONG Increment, BOOLEAN Wait)
{
    LONG prev;

    UNREFERENCED_PARAMETER(Increment);
    UNREFERENCED_PARAMETER(Wait);
    if (Event == NULL)
        return 0;
    prev = Event->Header.SignalState;
    Event->Header.SignalState = 1;
    return prev;
}

VOID
KeClearEvent(PKEVENT Event)
{
    if (Event != NULL)
        Event->Header.SignalState = 0;
}

VOID
KeInitializeMutex(PKMUTEX Mutex, ULONG Level)
{
    UNREFERENCED_PARAMETER(Level);
    if (Mutex == NULL)
        return;
    Mutex->Header.Type = G9_DISP_TYPE_MUTEX;
    Mutex->Header.Reserved[0] = 0;
    Mutex->Header.Reserved[1] = 0;
    Mutex->Header.Reserved[2] = 0;
    Mutex->Header.SignalState = 1;
    Mutex->Depth = 0;
}

LONG
KeReleaseMutex(PKMUTEX Mutex, BOOLEAN Wait)
{
    LONG prev;

    UNREFERENCED_PARAMETER(Wait);
    if (Mutex == NULL)
        return 0;
    prev = Mutex->Header.SignalState;
    if (Mutex->Depth > 0)
        Mutex->Depth--;
    if (Mutex->Depth == 0)
        Mutex->Header.SignalState = 1;
    return prev;
}

NTSTATUS
KeWaitForSingleObject(PVOID Object,
                      KWAIT_REASON WaitReason,
                      KPROCESSOR_MODE WaitMode,
                      BOOLEAN Alertable,
                      PLARGE_INTEGER Timeout)
{
    DISPATCHER_HEADER *hdr = (DISPATCHER_HEADER *)Object;

    UNREFERENCED_PARAMETER(WaitReason);
    UNREFERENCED_PARAMETER(WaitMode);
    UNREFERENCED_PARAMETER(Alertable);

    if (hdr == NULL)
        return STATUS_INVALID_PARAMETER;

    if (hdr->Type == G9_DISP_TYPE_MUTEX) {
        PKMUTEX mutex = (PKMUTEX)Object;
        mutex->Depth++;
        mutex->Header.SignalState = 0;
        return STATUS_SUCCESS;
    }

    if (hdr->Type == G9_DISP_TYPE_EVENT_NOTIFICATION ||
        hdr->Type == G9_DISP_TYPE_EVENT_SYNC) {
        if (hdr->SignalState != 0) {
            if (hdr->Type == G9_DISP_TYPE_EVENT_SYNC)
                hdr->SignalState = 0;
            return STATUS_SUCCESS;
        }
        if (Timeout == NULL) {
            /* Single-thread polled mode cannot wait infinitely on an unsignaled
             * event; fail closed rather than hanging the CPU. */
            DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                       "AppleBcmWifi(port): refusing infinite wait on "
                       "unsignaled KEVENT in single-thread polled mode\n");
            return STATUS_INVALID_DEVICE_STATE;
        }
        if (Timeout->QuadPart == 0)
            return STATUS_TIMEOUT;
        if (Timeout->QuadPart > 0)
            return STATUS_NOT_SUPPORTED;
        {
            uint64_t ticks100ns =
                (uint64_t)(-(Timeout->QuadPart + 1LL)) + 1ULL;
            uint64_t us = (ticks100ns + 9ULL) / 10ULL;
            g9_rt_delay_u64_us(us);
        }
        return STATUS_TIMEOUT;
    }

    return STATUS_INVALID_PARAMETER;
}

#define G9_RUNDOWN_ACTIVE ((ULONG_PTR)1)
#define G9_RUNDOWN_INC    ((ULONG_PTR)2)

VOID
ExInitializeRundownProtection(PEX_RUNDOWN_REF RunRef)
{
    if (RunRef != NULL)
        __atomic_store_n(&RunRef->Count, (ULONG_PTR)0, __ATOMIC_RELEASE);
}

VOID
ExReInitializeRundownProtection(PEX_RUNDOWN_REF RunRef)
{
    ExInitializeRundownProtection(RunRef);
}

BOOLEAN
ExAcquireRundownProtection(PEX_RUNDOWN_REF RunRef)
{
    ULONG_PTR cur;

    if (RunRef == NULL)
        return FALSE;
    cur = __atomic_load_n(&RunRef->Count, __ATOMIC_ACQUIRE);
    for (;;) {
        if ((cur & G9_RUNDOWN_ACTIVE) != 0)
            return FALSE;
        if (cur > ((ULONG_PTR)-1) - G9_RUNDOWN_INC)
            return FALSE;
        if (__atomic_compare_exchange_n(&RunRef->Count, &cur,
                                        cur + G9_RUNDOWN_INC, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return TRUE;
    }
}

VOID
ExReleaseRundownProtection(PEX_RUNDOWN_REF RunRef)
{
    ULONG_PTR cur;

    if (RunRef == NULL)
        return;
    cur = __atomic_load_n(&RunRef->Count, __ATOMIC_ACQUIRE);
    for (;;) {
        if ((cur & ~G9_RUNDOWN_ACTIVE) < G9_RUNDOWN_INC)
            return;
        if (__atomic_compare_exchange_n(&RunRef->Count, &cur,
                                        cur - G9_RUNDOWN_INC, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return;
    }
}

VOID
ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF RunRef)
{
    ULONG_PTR prev;

    if (RunRef == NULL)
        return;
    prev = __atomic_fetch_or(&RunRef->Count, G9_RUNDOWN_ACTIVE,
                             __ATOMIC_ACQ_REL);
    if ((prev & ~G9_RUNDOWN_ACTIVE) != 0) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "AppleBcmWifi(port): ExWaitForRundownProtectionRelease "
                   "called with %Iu active holder(s) in single-thread mode; "
                   "leaving rundown closed\n",
                   (SIZE_T)(prev >> 1));
    }
}

/* ==========================================================================
 * PCI config-space bridge & context initializer
 * ========================================================================== */

ULONG
G9BcmPortBusGetData(PVOID Context,
                    ULONG DataType,
                    PVOID Buffer,
                    ULONG Offset,
                    ULONG Length)
{
    int got;

    UNREFERENCED_PARAMETER(Context);
    if (DataType != PCI_WHICHSPACE_CONFIG || Buffer == NULL || Length == 0)
        return 0;

    got = g9_config_read((unsigned)Offset, Buffer, (unsigned)Length);
    if (got < 0 || (ULONG)got != Length) {
        g9_rt_zero(Buffer, Length);
        return 0;
    }
    return (ULONG)got;
}

ULONG
G9BcmPortBusSetData(PVOID Context,
                    ULONG DataType,
                    PVOID Buffer,
                    ULONG Offset,
                    ULONG Length)
{
    int wrote;

    UNREFERENCED_PARAMETER(Context);
    if (DataType != PCI_WHICHSPACE_CONFIG || Buffer == NULL || Length == 0)
        return 0;

    wrote = g9_config_write((unsigned)Offset, Buffer, (unsigned)Length);
    if (wrote < 0 || (ULONG)wrote != Length)
        return 0;
    return (ULONG)wrote;
}

NTSTATUS
AppleBcmWifiPortInitContext(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
                            PUCHAR Bar0,
                            ULONG Bar0Length,
                            ULONG64 Bar0Physical,
                            PUCHAR Bar2,
                            ULONG Bar2Length,
                            ULONG64 Bar2Physical)
{
    if (Context == NULL || Bar0 == NULL || Bar0Length == 0)
        return STATUS_INVALID_PARAMETER;

    g9_rt_zero(Context, sizeof(*Context));
    Context->Bar0 = Bar0;
    Context->Bar0Length = Bar0Length;
    Context->Bar0Physical.QuadPart = (LONGLONG)Bar0Physical;
    Context->Bar2 = Bar2;
    Context->Bar2Length = Bar2Length;
    Context->Bar2Physical.QuadPart = (LONGLONG)Bar2Physical;

    Context->BusInterface.Size = (USHORT)sizeof(BUS_INTERFACE_STANDARD);
    Context->BusInterface.Version = 1;
    Context->BusInterface.Context = Context;
    Context->BusInterface.GetBusData = G9BcmPortBusGetData;
    Context->BusInterface.SetBusData = G9BcmPortBusSetData;
    Context->BusInterfaceAcquired = TRUE;

    ExInitializeRundownProtection(&Context->HwRundown);
    return STATUS_SUCCESS;
}

/* ==========================================================================
 * DART client & DMA arena runtime (strictly enforces DART translation via
 * g9_dma_* and fail-safe leak-on-unmap-failure semantics)
 * ========================================================================== */

NTSTATUS
AppleBcmWifiPortSetDartPartition(PAPPLE_BCM_DART_CLIENT Client,
                                 uint64_t PartitionBase,
                                 uint64_t PartitionLength)
{
    const uint64_t granule = NTASI_DART_CLIENT_PAGE_SIZE;

    if (Client == NULL || PartitionLength == 0)
        return STATUS_INVALID_PARAMETER;
    if ((PartitionBase & (granule - 1u)) != 0 ||
        (PartitionLength & (granule - 1u)) != 0 ||
        PartitionLength > UINT64_MAX - PartitionBase)
        return STATUS_INVALID_PARAMETER;

    Client->PartitionBase = PartitionBase;
    Client->PartitionLength = PartitionLength;
    return STATUS_SUCCESS;
}

NTSTATUS
AppleBcmDartClientOpen(WDFDEVICE Device,
                       PAPPLE_BCM_DART_CLIENT Client,
                       PCSTR LogPrefix)
{
    UNREFERENCED_PARAMETER(LogPrefix);
    if (Client == NULL)
        return STATUS_INVALID_PARAMETER;

    g9_rt_zero(Client, sizeof(*Client));
    Client->Device = Device;
    KeInitializeEvent(&Client->ProviderArrived, NotificationEvent, TRUE);
    Client->TargetOpen = TRUE;
    Client->PageShift = NTASI_DART_CLIENT_PAGE_SHIFT;
    Client->PaWidth = NTASI_DART_CLIENT_PA_WIDTH;
    Client->CacheType = MmCached;
    Client->LastStep = (uint8_t)NTASI_DART_CLIENT_STEP_TARGET_OPEN;
    return STATUS_SUCCESS;
}

VOID
AppleBcmDartClientSetBypassTarget(PAPPLE_BCM_DART_CLIENT Client,
                                  uint64_t DartBase,
                                  uint32_t Sid,
                                  uint32_t PteFormat)
{
    UNREFERENCED_PARAMETER(DartBase);
    UNREFERENCED_PARAMETER(Sid);
    UNREFERENCED_PARAMETER(PteFormat);
    if (Client != NULL)
        Client->BypassMode = FALSE;
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
               "AppleBcmWifi(dart): refusing Windows MMIO DART bypass mode in "
               "UEFI port; DART translation must go through g9_dma_map\n");
}

NTSTATUS
AppleBcmDartClientAcquire(PAPPLE_BCM_DART_CLIENT Client,
                          uint32_t Rid,
                          uint32_t Sid,
                          PCSTR LogPrefix)
{
    const char *prefix = LogPrefix != NULL ? LogPrefix : "AppleBcmWifi";

    if (Client == NULL || !Client->TargetOpen)
        return STATUS_INVALID_DEVICE_STATE;

    Client->Rid = Rid;
    Client->RequestedRid = Rid;
    Client->RequestedSid = Sid;
    Client->ProviderSid = Sid;
    Client->PageShift = NTASI_DART_CLIENT_PAGE_SHIFT;
    Client->PaWidth = NTASI_DART_CLIENT_PA_WIDTH;
    Client->Acquired = TRUE;
    Client->ReleaseConfirmed = FALSE;
    Client->LastStep = (uint8_t)NTASI_DART_CLIENT_STEP_ACQUIRED;
    Client->LastCoreStatus = NTASI_DART_CLIENT_OK;
    Client->LastCoreStatusText = "ok";

    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
               "%s(dart): acquired UEFI DART client rid=0x%x sid=%u "
               "granule=%u KiB pa-width=%u\n",
               prefix, Rid, Sid,
               (unsigned)(NTASI_DART_CLIENT_PAGE_SIZE / 1024u),
               Client->PaWidth);
    return STATUS_SUCCESS;
}

NTSTATUS
AppleBcmDartArenaCreate(PAPPLE_BCM_DART_CLIENT Client,
                        PAPPLE_BCM_DART_ARENA Arena,
                        SIZE_T Length,
                        PCSTR LogPrefix)
{
    const char *prefix = LogPrefix != NULL ? LogPrefix : "AppleBcmWifi";
    const uint64_t granule = NTASI_DART_CLIENT_PAGE_SIZE;
    const uint64_t paLimit = NTASI_DART_CLIENT_PA_LIMIT;
    uint64_t mappedLength;
    void *va = NULL;
    unsigned long long pa = 0;
    unsigned long long iova = 0;
    BOOLEAN iovaValid;

    if (Arena == NULL)
        return STATUS_INVALID_PARAMETER;
    g9_rt_zero(Arena, sizeof(*Arena));

    if (Client == NULL || !Client->Acquired)
        return STATUS_INVALID_DEVICE_STATE;
    if (Length == 0 || (uint64_t)Length > UINT64_MAX - (granule - 1u))
        return STATUS_INVALID_PARAMETER;

    mappedLength = ((uint64_t)Length + granule - 1u) & ~(granule - 1u);
    if (Client->PartitionLength != 0 && mappedLength > Client->PartitionLength) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "%s(dart): arena length 0x%llx exceeds configured DART "
                   "partition length 0x%llx\n",
                   prefix, (unsigned long long)mappedLength,
                   (unsigned long long)Client->PartitionLength);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (g9_dma_alloc((unsigned long long)mappedLength,
                     (unsigned long long)granule, &va, &pa) != 1 ||
        va == NULL) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "%s(dart): g9_dma_alloc(0x%llx, align 0x%llx) failed\n",
                   prefix, (unsigned long long)mappedLength,
                   (unsigned long long)granule);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if ((pa & (granule - 1u)) != 0 || pa >= paLimit ||
        mappedLength > paLimit - pa) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "%s(dart): g9_dma_alloc returned PA 0x%llx (+0x%llx) "
                   "unaligned or outside 42-bit DART PA ceiling\n",
                   prefix, pa, (unsigned long long)mappedLength);
        g9_dma_free(va, pa, (unsigned long long)mappedLength);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    g9_rt_zero(va, (SIZE_T)mappedLength);
    KeMemoryBarrier();
    g9_dma_sync_for_device(va, (unsigned long long)mappedLength);

    if (g9_dma_map(pa, (unsigned long long)mappedLength, &iova) != 1) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "%s(dart): g9_dma_map(pa=0x%llx len=0x%llx) failed; "
                   "refusing untranslated DMA\n",
                   prefix, pa, (unsigned long long)mappedLength);
        g9_dma_free(va, pa, (unsigned long long)mappedLength);
        return STATUS_DEVICE_NOT_READY;
    }

    iovaValid = (BOOLEAN)(iova != 0ULL &&
                          (iova & (granule - 1u)) == 0ULL &&
                          mappedLength <= UINT64_MAX - iova);
    if (iovaValid && Client->PartitionLength != 0) {
        if (iova < Client->PartitionBase ||
            (iova - Client->PartitionBase) > Client->PartitionLength ||
            mappedLength >
                Client->PartitionLength - (iova - Client->PartitionBase))
            iovaValid = FALSE;
    }

    if (!iovaValid) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "%s(dart): g9_dma_map returned invalid/out-of-partition "
                   "IOVA 0x%llx len 0x%llx\n",
                   prefix, iova, (unsigned long long)mappedLength);
        if (iova != 0ULL && (iova & (granule - 1u)) == 0ULL &&
            mappedLength <= UINT64_MAX - iova &&
            g9_dma_unmap(iova, (unsigned long long)mappedLength) == 1) {
            g9_dma_free(va, pa, (unsigned long long)mappedLength);
        } else {
            DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                       "%s(dart): PTE retraction unconfirmed; intentionally "
                       "LEAKING arena pa=0x%llx len=0x%llx\n",
                       prefix, pa, (unsigned long long)mappedLength);
        }
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Arena->BaseVirtual = va;
    Arena->RawLength = (SIZE_T)mappedLength;
    Arena->AlignedVirtual = (PUCHAR)va;
    Arena->AlignedPhysical = (uint64_t)pa;
    Arena->Iova = (uint64_t)iova;
    Arena->Length = mappedLength;
    Arena->Offset = 0;
    Arena->Mapped = TRUE;
    Arena->CacheType = Client->CacheType;

    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
               "%s(dart): arena mapped va=%p pa=0x%llx iova=0x%llx "
               "len=0x%llx\n",
               prefix, Arena->AlignedVirtual,
               (unsigned long long)Arena->AlignedPhysical,
               (unsigned long long)Arena->Iova,
               (unsigned long long)Arena->Length);
    return STATUS_SUCCESS;
}

VOID
AppleBcmDartArenaDestroy(PAPPLE_BCM_DART_CLIENT Client,
                         PAPPLE_BCM_DART_ARENA Arena,
                         PCSTR LogPrefix)
{
    const char *prefix = LogPrefix != NULL ? LogPrefix : "AppleBcmWifi";

    UNREFERENCED_PARAMETER(Client);
    if (Arena == NULL)
        return;

    if (Arena->Mapped) {
        if (g9_dma_unmap((unsigned long long)Arena->Iova,
                         (unsigned long long)Arena->Length) != 1) {
            DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                       "%s(dart): g9_dma_unmap(iova=0x%llx len=0x%llx) "
                       "failed; intentionally LEAKING arena pages rather than "
                       "freeing memory the DART may still translate\n",
                       prefix, (unsigned long long)Arena->Iova,
                       (unsigned long long)Arena->Length);
            g9_rt_zero(Arena, sizeof(*Arena));
            return;
        }
        Arena->Mapped = FALSE;
    }

    if (Arena->BaseVirtual != NULL) {
        g9_dma_free(Arena->BaseVirtual,
                    (unsigned long long)Arena->AlignedPhysical,
                    (unsigned long long)Arena->RawLength);
    }
    g9_rt_zero(Arena, sizeof(*Arena));
}

BOOLEAN
AppleBcmDartArenaAlloc(PAPPLE_BCM_DART_ARENA Arena,
                       SIZE_T Length,
                       SIZE_T Alignment,
                       PVOID *Virtual,
                       uint64_t *Iova)
{
    SIZE_T aligned;

    if (Virtual != NULL)
        *Virtual = NULL;
    if (Iova != NULL)
        *Iova = 0;
    if (Arena == NULL || !Arena->Mapped || Length == 0 || Alignment == 0 ||
        (Alignment & (Alignment - 1u)) != 0)
        return FALSE;

    if (Arena->Offset > ((SIZE_T)-1) - (Alignment - 1u))
        return FALSE;
    aligned = (Arena->Offset + Alignment - 1u) & ~(Alignment - 1u);
    if (aligned > (SIZE_T)Arena->Length ||
        Length > (SIZE_T)Arena->Length - aligned)
        return FALSE;

    if (Virtual != NULL)
        *Virtual = Arena->AlignedVirtual + aligned;
    if (Iova != NULL)
        *Iova = Arena->Iova + (uint64_t)aligned;
    Arena->Offset = aligned + Length;
    return TRUE;
}

VOID
AppleBcmDartArenaReset(PAPPLE_BCM_DART_ARENA Arena)
{
    if (Arena == NULL)
        return;
    Arena->Offset = 0;
    if (Arena->Mapped && Arena->AlignedVirtual != NULL) {
        g9_rt_zero(Arena->AlignedVirtual, (SIZE_T)Arena->Length);
        KeMemoryBarrier();
        g9_dma_sync_for_device(Arena->AlignedVirtual,
                               (unsigned long long)Arena->Length);
    }
}

VOID
AppleBcmDartClientClose(PAPPLE_BCM_DART_CLIENT Client, PCSTR LogPrefix)
{
    UNREFERENCED_PARAMETER(LogPrefix);
    if (Client == NULL)
        return;
    Client->ReleaseConfirmed = TRUE;
    Client->Acquired = FALSE;
    Client->TargetOpen = FALSE;
    Client->Token = 0;
}

/* ==========================================================================
 * Fail-closed WDF stubs (registry & KMDF device-framework APIs absent in UEFI)
 * ========================================================================== */

WDFDRIVER
WdfGetDriver(VOID)
{
    return NULL;
}

NTSTATUS
WdfDriverOpenParametersRegistryKey(WDFDRIVER Driver,
                                   ULONG DesiredAccess,
                                   PWDF_OBJECT_ATTRIBUTES KeyAttributes,
                                   WDFKEY *Key)
{
    UNREFERENCED_PARAMETER(Driver);
    UNREFERENCED_PARAMETER(DesiredAccess);
    UNREFERENCED_PARAMETER(KeyAttributes);
    if (Key != NULL)
        *Key = NULL;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS
WdfRegistryQueryULong(WDFKEY Key, PCUNICODE_STRING ValueName, PULONG Value)
{
    UNREFERENCED_PARAMETER(Key);
    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(Value);
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS
WdfRegistryQueryValue(WDFKEY Key,
                      PCUNICODE_STRING ValueName,
                      ULONG ValueLength,
                      PVOID Value,
                      PULONG ValueLengthQueried,
                      PULONG ValueType)
{
    UNREFERENCED_PARAMETER(Key);
    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(ValueLength);
    UNREFERENCED_PARAMETER(Value);
    if (ValueLengthQueried != NULL)
        *ValueLengthQueried = 0;
    if (ValueType != NULL)
        *ValueType = REG_NONE;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS
WdfRegistryAssignULong(WDFKEY Key, PCUNICODE_STRING ValueName, ULONG Value)
{
    UNREFERENCED_PARAMETER(Key);
    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(Value);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
WdfRegistryAssignValue(WDFKEY Key,
                       PCUNICODE_STRING ValueName,
                       ULONG ValueType,
                       ULONG ValueLength,
                       PVOID Value)
{
    UNREFERENCED_PARAMETER(Key);
    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(ValueType);
    UNREFERENCED_PARAMETER(ValueLength);
    UNREFERENCED_PARAMETER(Value);
    return STATUS_NOT_SUPPORTED;
}

VOID
WdfRegistryClose(WDFKEY Key)
{
    UNREFERENCED_PARAMETER(Key);
}

VOID
WdfDeviceSetFailed(WDFDEVICE Device, WDF_DEVICE_FAILED_ACTION FailedAction)
{
    UNREFERENCED_PARAMETER(Device);
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
               "AppleBcmWifi(port): WdfDeviceSetFailed(action=%u)\n",
               (unsigned)FailedAction);
}

/* ==========================================================================
 * ISO-3166 alpha-2 validation (exact MIT logic from AppleWifiCommon)
 * ========================================================================== */

int
AppleWifiCountryIsValid(const char Code[2])
{
    uint8_t a;
    uint8_t b;

    if (Code == NULL)
        return 0;
    a = (uint8_t)Code[0];
    b = (uint8_t)Code[1];
    if (a < 'A' || a > 'Z' || b < 'A' || b > 'Z')
        return 0;
    if ((a == 'X' && b == 'X') ||
        (a == 'X' && b == 'Z') ||
        (a == 'Z' && b == 'Z'))
        return 0;
    return 1;
}

/* ==========================================================================
 * Hardware -> host application callback dispatchers
 * ========================================================================== */

VOID
AppleBcmWifiIndicateReceive(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
                            const UCHAR *Frame,
                            ULONG FrameLength)
{
    if (Context != NULL && Context->PortCallbacks.OnRxFrame != NULL)
        (void)Context->PortCallbacks.OnRxFrame(Context, Frame, FrameLength);
}

BOOLEAN
AppleBcmWifiIndicateReceiveDeferred(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
                                    const UCHAR *Frame,
                                    ULONG FrameLength)
{
    if (Context != NULL && Context->PortCallbacks.OnRxFrame != NULL)
        return Context->PortCallbacks.OnRxFrame(Context, Frame, FrameLength);
    return FALSE;
}

VOID
AppleBcmWifiFlushRxNotification(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context)
{
    if (Context != NULL && Context->PortCallbacks.OnFlushRx != NULL)
        Context->PortCallbacks.OnFlushRx(Context);
}

VOID
AppleBcmWifiNotifyTxSpaceAvailable(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context)
{
    if (Context != NULL && Context->PortCallbacks.OnTxSpaceAvailable != NULL)
        Context->PortCallbacks.OnTxSpaceAvailable(Context);
}

VOID
AppleBcmWifiIndicateEvent(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
                          const struct apple_bcm_wifi_event *Event)
{
    if (Context != NULL && Context->PortCallbacks.OnEvent != NULL)
        Context->PortCallbacks.OnEvent(Context, Event);
}

VOID
AppleBcmWifiScheduleRuntimeRecovery(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
                                    ULONG TrapAddress)
{
    if (Context != NULL && Context->PortCallbacks.OnRuntimeRecovery != NULL) {
        Context->PortCallbacks.OnRuntimeRecovery(Context, TrapAddress);
    } else {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "AppleBcmWifi(port): runtime recovery requested "
                   "(trap=0x%08lx); no recovery callback installed\n",
                   TrapAddress);
    }
}

VOID
AppleBcmWifiHwPublishTelemetryNow(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context)
{
    AppleBcmWifiHwPublishTelemetryAtSite(Context, 0u, TRUE);
}

VOID
AppleBcmWifiHwPublishTelemetryAtSite(PAPPLE_BCM_WIFI_DEVICE_CONTEXT Context,
                                     uint32_t Site,
                                     BOOLEAN Flush)
{
    if (Context != NULL && Context->PortCallbacks.OnTelemetryPublish != NULL)
        Context->PortCallbacks.OnTelemetryPublish(Context, Site, Flush);
}
