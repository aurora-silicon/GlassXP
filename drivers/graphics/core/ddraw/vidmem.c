/*
 * vidmem.c - Bounded Win98 SE / DirectDraw-compatible VidMem* heap manager
 * for Glass9x DDRAW.DLL.
 *
 * Implements the six WINAPI (__stdcall) exports required by retail Windows 98
 * SE DSOUND.DLL (and compatible DirectDraw heap clients):
 *   - VidMemInit        (stdcall, 20 bytes)
 *   - VidMemFini        (stdcall,  4 bytes)
 *   - VidMemAlloc       (stdcall, 12 bytes)
 *   - VidMemFree        (stdcall,  8 bytes)
 *   - VidMemAmountFree  (stdcall,  4 bytes)
 *   - VidMemLargestFree (stdcall,  4 bytes)
 *
 * See vidmem.md for the verified Win98 SE binary ABI and failure-mode record.
 * Freestanding Win95/98SE/Me i486 PE32 compatible: zero CRT imports, strictly
 * bounded metadata nodes and active heap counts, per-heap CRITICAL_SECTION.
 */
#ifdef G9VM_HOST_E2E
#include "vidmem_host_shim.h"
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef WINVER
#define WINVER 0x0400
#endif
#ifndef _WIN32_WINDOWS
#define _WIN32_WINDOWS 0x0400
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0400
#endif
#ifndef DIRECTDRAW_VERSION
#define DIRECTDRAW_VERSION 0x0700
#endif
#include <windows.h>
#include <ddraw.h>
#include <dmemmgr.h>
#endif

/* Public prototypes missing from <dmemmgr.h>, verified against Win98 SE DDRAW.DLL. */
LPVMEMHEAP WINAPI VidMemInit(DWORD flags, FLATPTR start, FLATPTR width_or_end, DWORD height, DWORD pitch);
void WINAPI VidMemFini(LPVMEMHEAP pvmh);
DWORD WINAPI VidMemAmountFree(LPVMEMHEAP pvmh);
DWORD WINAPI VidMemLargestFree(LPVMEMHEAP pvmh);

#define G9VM_MAGIC_HEAP     0x4739564Du /* 'G9VM' */
#define G9VM_MAX_HEAPS      64u
#define G9VM_MAX_NODES      4096u
#define G9VM_RECT_MAX_W     0x7FFFu
#define G9VM_RECT_MAX_H     0xFFFFu
#define G9VM_RECT_SENTINEL  0x7FFFFFFFu

typedef struct G9VidMemHeap {
    VMEMHEAP pub;           /* offset 0: authentic dmemmgr.h / Win98 SE layout */
    DWORD magic;            /* G9VM_MAGIC_HEAP while live, 0 after VidMemFini */
    DWORD mode;             /* VMEMHEAP_LINEAR or VMEMHEAP_RECTANGULAR */
    FLATPTR start;          /* non-zero base FLATPTR */
    DWORD rect_w;           /* rectangular width (0 for linear) */
    DWORD rect_h;           /* rectangular height (0 for linear) */
    DWORD node_count;       /* live nodes across freeList + allocList (excluding sentinels) */
    DWORD alloc_count;      /* live allocations */
    CRITICAL_SECTION lock;  /* per-heap Win95-safe mutex */
} G9VidMemHeap;

#if defined(__i386__) && !defined(G9VM_HOST_E2E)
/* Compile-time ABI layout & prototype assertions against <dmemmgr.h> and Win98 SE DDRAW.DLL. */
typedef char g9vm_chk_heap_prefix[(__builtin_offsetof(G9VidMemHeap, pub) == 0u) ? 1 : -1];
typedef char g9vm_chk_heap_size[(sizeof(VMEMHEAP) >= 0xB8u) ? 1 : -1];
typedef char g9vm_chk_heap_flags[(__builtin_offsetof(VMEMHEAP, dwFlags) == 0x00u) ? 1 : -1];
typedef char g9vm_chk_heap_stride[(__builtin_offsetof(VMEMHEAP, stride) == 0x04u) ? 1 : -1];
typedef char g9vm_chk_heap_free[(__builtin_offsetof(VMEMHEAP, freeList) == 0x08u) ? 1 : -1];
typedef char g9vm_chk_heap_alloc[(__builtin_offsetof(VMEMHEAP, allocList) == 0x0Cu) ? 1 : -1];
typedef char g9vm_chk_heap_total[(__builtin_offsetof(VMEMHEAP, dwTotalSize) == 0x10u) ? 1 : -1];
typedef char g9vm_chk_heap_align[(__builtin_offsetof(VMEMHEAP, Alignment) == 0x24u) ? 1 : -1];

typedef char g9vm_chk_vmeml_next[(__builtin_offsetof(VMEML, next) == 0x00u) ? 1 : -1];
typedef char g9vm_chk_vmeml_ptr[(__builtin_offsetof(VMEML, ptr) == 0x04u) ? 1 : -1];
typedef char g9vm_chk_vmeml_size[(__builtin_offsetof(VMEML, size) == 0x08u) ? 1 : -1];

typedef char g9vm_chk_vmemr_next[(__builtin_offsetof(VMEMR, next) == 0x00u) ? 1 : -1];
typedef char g9vm_chk_vmemr_prev[(__builtin_offsetof(VMEMR, prev) == 0x04u) ? 1 : -1];
typedef char g9vm_chk_vmemr_ptr[(__builtin_offsetof(VMEMR, ptr) == 0x18u) ? 1 : -1];
typedef char g9vm_chk_vmemr_size[(__builtin_offsetof(VMEMR, size) == 0x1Cu) ? 1 : -1];
typedef char g9vm_chk_vmemr_x[(__builtin_offsetof(VMEMR, x) == 0x20u) ? 1 : -1];
typedef char g9vm_chk_vmemr_y[(__builtin_offsetof(VMEMR, y) == 0x24u) ? 1 : -1];
typedef char g9vm_chk_vmemr_cx[(__builtin_offsetof(VMEMR, cx) == 0x28u) ? 1 : -1];
typedef char g9vm_chk_vmemr_cy[(__builtin_offsetof(VMEMR, cy) == 0x2Cu) ? 1 : -1];
typedef char g9vm_chk_vmemr_flags[(__builtin_offsetof(VMEMR, flags) == 0x30u) ? 1 : -1];
typedef char g9vm_chk_flatptr_size[(sizeof(FLATPTR) == 4u) ? 1 : -1];

typedef FLATPTR (WINAPI *PFN_G9VM_Alloc)(LPVMEMHEAP, DWORD, DWORD);
typedef void (WINAPI *PFN_G9VM_Free)(LPVMEMHEAP, FLATPTR);
typedef char g9vm_chk_proto_alloc[
    __builtin_types_compatible_p(__typeof__(&VidMemAlloc), PFN_G9VM_Alloc) ? 1 : -1];
typedef char g9vm_chk_proto_free[
    __builtin_types_compatible_p(__typeof__(&VidMemFree), PFN_G9VM_Free) ? 1 : -1];
#endif

static volatile LONG g_vm_active_heaps = 0;

/* Exact i486 atomic add returning the new value (Win95 safe). */
static LONG vm_atomic_add(volatile LONG *ptr, LONG delta) {
#if defined(__i386__) && !defined(G9VM_HOST_E2E)
    LONG old_val = delta;
    __asm__ __volatile__(
        "lock xaddl %0, %1"
        : "+r"(old_val), "+m"(*ptr)
        :
        : "memory", "cc"
    );
    return old_val + delta;
#else
    return __sync_add_and_fetch(ptr, delta);
#endif
}

static void *vm_alloc_zero(DWORD size) {
    if (size == 0u) {
        return NULL;
    }
    return (void *)GlobalAlloc(GPTR, (SIZE_T)size);
}

static void vm_free_mem(void *ptr) {
    if (ptr != NULL) {
        (void)GlobalFree((HGLOBAL)ptr);
    }
}

static G9VidMemHeap *vm_from_public(LPVMEMHEAP pvmh) {
    G9VidMemHeap *h;
    if (pvmh == NULL) {
        return NULL;
    }
    h = (G9VidMemHeap *)pvmh;
    if (h->magic != G9VM_MAGIC_HEAP) {
        return NULL;
    }
    return h;
}

/* =========================================================================
 * Linear heap implementation (VMEMHEAP_LINEAR)
 *   - freeList is a NULL-terminated VMEML list sorted ascending by (size, ptr)
 *   - allocList is a NULL-terminated VMEML list
 * ========================================================================= */

static void vm_lin_insert_free(G9VidMemHeap *h, LPVMEML node) {
    LPVMEML *pp = (LPVMEML *)&h->pub.freeList;
    while (*pp != NULL) {
        LPVMEML cur = *pp;
        if (node->size < cur->size ||
            (node->size == cur->size && node->ptr < cur->ptr)) {
            break;
        }
        pp = &cur->next;
    }
    node->next = *pp;
    *pp = node;
}

static FLATPTR vm_lin_alloc(G9VidMemHeap *h, DWORD width, DWORD height) {
    DWORD raw_bytes;
    DWORD alloc_size;
    LPVMEML *pp;
    LPVMEML cur;
    FLATPTR result = (FLATPTR)0;

    if (width == 0u || height == 0u) {
        return (FLATPTR)0;
    }
    /* Prevent 32-bit overflow in (width * height + 3) & ~3. */
    if (width > (0xFFFFFFFFu - 3u) / height) {
        return (FLATPTR)0;
    }
    raw_bytes = width * height;
    alloc_size = (raw_bytes + 3u) & ~3u;
    if (alloc_size == 0u) {
        return (FLATPTR)0;
    }

    EnterCriticalSection(&h->lock);

    pp = (LPVMEML *)&h->pub.freeList;
    while (*pp != NULL && (*pp)->size < alloc_size) {
        pp = &(*pp)->next;
    }
    cur = *pp;
    if (cur != NULL) {
        if (cur->size == alloc_size) {
            /* Exact fit: reuse free node directly as alloc node (zero allocation). */
            *pp = cur->next;
            cur->next = (LPVMEML)h->pub.allocList;
            cur->bDiscardable = FALSE;
            h->pub.allocList = cur;
            h->alloc_count += 1u;
            result = cur->ptr;
        } else if (h->node_count < G9VM_MAX_NODES) {
            /* Split: allocate new node BEFORE mutating freeList or allocList. */
            LPVMEML alloc_node = (LPVMEML)vm_alloc_zero((DWORD)sizeof(VMEML));
            if (alloc_node != NULL) {
                alloc_node->ptr = cur->ptr;
                alloc_node->size = alloc_size;
                alloc_node->bDiscardable = FALSE;

                /* Unlink remainder, shrink it, and re-insert sorted by size. */
                *pp = cur->next;
                cur->ptr = (FLATPTR)((DWORD)cur->ptr + alloc_size);
                cur->size -= alloc_size;
                vm_lin_insert_free(h, cur);

                alloc_node->next = (LPVMEML)h->pub.allocList;
                h->pub.allocList = alloc_node;
                h->node_count += 1u;
                h->alloc_count += 1u;
                result = alloc_node->ptr;
            }
        }
    }

    LeaveCriticalSection(&h->lock);
    return result;
}

static void vm_lin_free(G9VidMemHeap *h, FLATPTR ptr) {
    LPVMEML *pp;
    LPVMEML blk = NULL;
    LPVMEML left_node = NULL;
    LPVMEML right_node = NULL;

    if (ptr == (FLATPTR)0) {
        return;
    }

    EnterCriticalSection(&h->lock);

    pp = (LPVMEML *)&h->pub.allocList;
    while (*pp != NULL) {
        if ((*pp)->ptr == ptr) {
            blk = *pp;
            *pp = blk->next;
            blk->next = NULL;
            if (h->alloc_count > 0u) {
                h->alloc_count -= 1u;
            }
            break;
        }
        pp = &(*pp)->next;
    }

    if (blk != NULL) {
        /* Detach adjacent left and/or right free blocks without 32-bit add wraparound. */
        pp = (LPVMEML *)&h->pub.freeList;
        while (*pp != NULL) {
            LPVMEML f = *pp;
            if (left_node == NULL &&
                blk->ptr >= f->ptr &&
                (DWORD)(blk->ptr - f->ptr) == f->size) {
                left_node = f;
                *pp = f->next;
                f->next = NULL;
                continue;
            }
            if (right_node == NULL &&
                f->ptr >= blk->ptr &&
                (DWORD)(f->ptr - blk->ptr) == blk->size) {
                right_node = f;
                *pp = f->next;
                f->next = NULL;
                continue;
            }
            pp = &f->next;
        }

        if (left_node != NULL) {
            blk->ptr = left_node->ptr;
            blk->size += left_node->size;
            vm_free_mem(left_node);
            if (h->node_count > 0u) {
                h->node_count -= 1u;
            }
        }
        if (right_node != NULL) {
            blk->size += right_node->size;
            vm_free_mem(right_node);
            if (h->node_count > 0u) {
                h->node_count -= 1u;
            }
        }
        blk->bDiscardable = FALSE;
        vm_lin_insert_free(h, blk);
    }

    LeaveCriticalSection(&h->lock);
}

static DWORD vm_lin_amount_free(G9VidMemHeap *h) {
    DWORD total = 0u;
    LPVMEML cur;

    EnterCriticalSection(&h->lock);
    for (cur = (LPVMEML)h->pub.freeList; cur != NULL; cur = cur->next) {
        if (cur->size > 0xFFFFFFFFu - total) {
            total = 0xFFFFFFFFu;
            break;
        }
        total += cur->size;
    }
    LeaveCriticalSection(&h->lock);
    return total;
}

static DWORD vm_lin_largest_free(G9VidMemHeap *h) {
    DWORD largest = 0u;
    LPVMEML cur;

    EnterCriticalSection(&h->lock);
    for (cur = (LPVMEML)h->pub.freeList; cur != NULL; cur = cur->next) {
        if (cur->size > largest) {
            largest = cur->size;
        }
    }
    LeaveCriticalSection(&h->lock);
    return largest;
}

static void vm_lin_fini(G9VidMemHeap *h) {
    LPVMEML cur;
    LPVMEML next;

    cur = (LPVMEML)h->pub.freeList;
    h->pub.freeList = NULL;
    while (cur != NULL) {
        next = cur->next;
        vm_free_mem(cur);
        cur = next;
    }

    cur = (LPVMEML)h->pub.allocList;
    h->pub.allocList = NULL;
    while (cur != NULL) {
        next = cur->next;
        vm_free_mem(cur);
        cur = next;
    }
}

/* =========================================================================
 * Rectangular heap implementation (VMEMHEAP_RECTANGULAR)
 *   - freeList and allocList are circular doubly-linked VMEMR lists with
 *     Win98 SE-compatible sentinel nodes (size == 0x7FFFFFFF).
 *   - freeList is ordered ascending by rectangle area (cx * cy).
 * ========================================================================= */

static void vm_rect_unlink(LPVMEMR node) {
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->next = node;
    node->prev = node;
}

static void vm_rect_insert_before(LPVMEMR pos, LPVMEMR node) {
    node->next = pos;
    node->prev = pos->prev;
    pos->prev->next = node;
    pos->prev = node;
}

static void vm_rect_fill_node(
    const G9VidMemHeap *h,
    LPVMEMR node,
    LPVMEMR sentinel,
    DWORD x,
    DWORD y,
    DWORD cx,
    DWORD cy,
    DWORD flags)
{
    node->x = x;
    node->y = y;
    node->cx = cx;
    node->cy = cy;
    node->size = (cx << 16u) | cy;
    node->ptr = (FLATPTR)((DWORD)h->start + y * h->pub.stride + x);
    node->flags = flags;
    node->pBits = (FLATPTR)0;
    node->bDiscardable = FALSE;
    node->pUp = sentinel;
    node->pDown = sentinel;
    node->pLeft = sentinel;
    node->pRight = sentinel;
}

static void vm_rect_insert_free(G9VidMemHeap *h, LPVMEMR node) {
    LPVMEMR sent = (LPVMEMR)h->pub.freeList;
    LPVMEMR cur = sent->next;
    DWORD area = node->cx * node->cy;

    while (cur != sent && cur->size != G9VM_RECT_SENTINEL) {
        DWORD cur_area = cur->cx * cur->cy;
        if (area < cur_area ||
            (area == cur_area && (node->y < cur->y ||
                                  (node->y == cur->y && node->x < cur->x)))) {
            break;
        }
        cur = cur->next;
    }
    vm_rect_insert_before(cur, node);
}

static FLATPTR vm_rect_alloc(G9VidMemHeap *h, DWORD width, DWORD height) {
    DWORD aligned_w;
    LPVMEMR free_sent;
    LPVMEMR alloc_sent;
    LPVMEMR cur;
    FLATPTR result = (FLATPTR)0;

    if (width == 0u || height == 0u ||
        width >= G9VM_RECT_MAX_W || height >= G9VM_RECT_MAX_H) {
        return (FLATPTR)0;
    }
    aligned_w = (width + 3u) & ~3u;
    if (aligned_w == 0u || aligned_w >= G9VM_RECT_MAX_W) {
        return (FLATPTR)0;
    }

    EnterCriticalSection(&h->lock);

    free_sent = (LPVMEMR)h->pub.freeList;
    alloc_sent = (LPVMEMR)h->pub.allocList;
    cur = free_sent->next;
    while (cur != free_sent && cur->size != G9VM_RECT_SENTINEL) {
        if (cur->cx >= aligned_w && cur->cy >= height) {
            break;
        }
        cur = cur->next;
    }

    if (cur != free_sent && cur->size != G9VM_RECT_SENTINEL) {
        DWORD rem_w = cur->cx - aligned_w;
        DWORD rem_h = cur->cy - height;
        DWORD need_extra = 0u;
        LPVMEMR r1 = NULL;
        LPVMEMR r2 = NULL;
        int ok = 1;

        if (rem_w > 0u) {
            need_extra += 1u;
        }
        if (rem_h > 0u) {
            need_extra += 1u;
        }

        if (need_extra > G9VM_MAX_NODES || h->node_count > G9VM_MAX_NODES - need_extra) {
            ok = 0;
        }
        if (ok && need_extra >= 1u) {
            r1 = (LPVMEMR)vm_alloc_zero((DWORD)sizeof(VMEMR));
            if (r1 == NULL) {
                ok = 0;
            }
        }
        if (ok && need_extra == 2u) {
            r2 = (LPVMEMR)vm_alloc_zero((DWORD)sizeof(VMEMR));
            if (r2 == NULL) {
                vm_free_mem(r1);
                r1 = NULL;
                ok = 0;
            }
        }

        if (ok) {
            DWORD base_x = cur->x;
            DWORD base_y = cur->y;
            DWORD orig_cx = cur->cx;
            DWORD orig_cy = cur->cy;

            vm_rect_unlink(cur);

            if (rem_w > 0u && rem_h == 0u) {
                vm_rect_fill_node(h, r1, free_sent, base_x + aligned_w, base_y, rem_w, orig_cy, 1u);
                vm_rect_insert_free(h, r1);
                h->node_count += 1u;
            } else if (rem_w == 0u && rem_h > 0u) {
                vm_rect_fill_node(h, r1, free_sent, base_x, base_y + height, orig_cx, rem_h, 1u);
                vm_rect_insert_free(h, r1);
                h->node_count += 1u;
            } else if (rem_w > 0u && rem_h > 0u) {
                if (rem_w >= rem_h) {
                    vm_rect_fill_node(h, r1, free_sent, base_x + aligned_w, base_y, rem_w, orig_cy, 1u);
                    vm_rect_fill_node(h, r2, free_sent, base_x, base_y + height, aligned_w, rem_h, 1u);
                } else {
                    vm_rect_fill_node(h, r1, free_sent, base_x, base_y + height, orig_cx, rem_h, 1u);
                    vm_rect_fill_node(h, r2, free_sent, base_x + aligned_w, base_y, rem_w, height, 1u);
                }
                vm_rect_insert_free(h, r1);
                vm_rect_insert_free(h, r2);
                h->node_count += 2u;
            }

            vm_rect_fill_node(h, cur, alloc_sent, base_x, base_y, aligned_w, height, 0u);
            vm_rect_insert_before(alloc_sent->next, cur);
            h->alloc_count += 1u;
            result = cur->ptr;
        }
    }

    LeaveCriticalSection(&h->lock);
    return result;
}

static void vm_rect_free(G9VidMemHeap *h, FLATPTR ptr) {
    LPVMEMR free_sent;
    LPVMEMR alloc_sent;
    LPVMEMR cur;
    LPVMEMR blk = NULL;

    if (ptr == (FLATPTR)0) {
        return;
    }

    EnterCriticalSection(&h->lock);

    free_sent = (LPVMEMR)h->pub.freeList;
    alloc_sent = (LPVMEMR)h->pub.allocList;
    cur = alloc_sent->next;
    while (cur != alloc_sent && cur->size != G9VM_RECT_SENTINEL) {
        if (cur->ptr == ptr) {
            blk = cur;
            vm_rect_unlink(blk);
            if (h->alloc_count > 0u) {
                h->alloc_count -= 1u;
            }
            break;
        }
        cur = cur->next;
    }

    if (blk != NULL) {
        /* Iteratively merge exact shared edges; each merge strictly lowers node_count. */
        DWORD budget = h->node_count;
        int merged = 1;
        while (merged && budget > 0u) {
            LPVMEMR f = free_sent->next;
            merged = 0;
            while (f != free_sent && f->size != G9VM_RECT_SENTINEL) {
                if (f->y == blk->y && f->cy == blk->cy) {
                    if (f->x + f->cx == blk->x) {
                        blk->x = f->x;
                        blk->cx += f->cx;
                        merged = 1;
                    } else if (blk->x + blk->cx == f->x) {
                        blk->cx += f->cx;
                        merged = 1;
                    }
                } else if (f->x == blk->x && f->cx == blk->cx) {
                    if (f->y + f->cy == blk->y) {
                        blk->y = f->y;
                        blk->cy += f->cy;
                        merged = 1;
                    } else if (blk->y + blk->cy == f->y) {
                        blk->cy += f->cy;
                        merged = 1;
                    }
                }
                if (merged) {
                    vm_rect_unlink(f);
                    vm_free_mem(f);
                    if (h->node_count > 0u) {
                        h->node_count -= 1u;
                    }
                    budget -= 1u;
                    break;
                }
                f = f->next;
            }
        }

        vm_rect_fill_node(h, blk, free_sent, blk->x, blk->y, blk->cx, blk->cy, 1u);
        vm_rect_insert_free(h, blk);
    }

    LeaveCriticalSection(&h->lock);
}

static DWORD vm_rect_amount_free(G9VidMemHeap *h) {
    DWORD total = 0u;
    LPVMEMR sent;
    LPVMEMR cur;

    EnterCriticalSection(&h->lock);
    sent = (LPVMEMR)h->pub.freeList;
    for (cur = sent->next; cur != sent && cur->size != G9VM_RECT_SENTINEL; cur = cur->next) {
        DWORD area = cur->cx * cur->cy;
        if (area > 0xFFFFFFFFu - total) {
            total = 0xFFFFFFFFu;
            break;
        }
        total += area;
    }
    LeaveCriticalSection(&h->lock);
    return total;
}

static void vm_rect_free_list(LPVMEMR sent) {
    LPVMEMR cur;
    LPVMEMR next;
    if (sent == NULL) {
        return;
    }
    cur = sent->next;
    while (cur != NULL && cur != sent && cur->size != G9VM_RECT_SENTINEL) {
        next = cur->next;
        vm_free_mem(cur);
        cur = next;
    }
    vm_free_mem(sent);
}

static void vm_rect_fini(G9VidMemHeap *h) {
    LPVMEMR free_sent = (LPVMEMR)h->pub.freeList;
    LPVMEMR alloc_sent = (LPVMEMR)h->pub.allocList;
    h->pub.freeList = NULL;
    h->pub.allocList = NULL;
    vm_rect_free_list(free_sent);
    vm_rect_free_list(alloc_sent);
}

/* =========================================================================
 * Exported DDRAW.DLL VidMem* API
 * ========================================================================= */

LPVMEMHEAP WINAPI VidMemInit(
    DWORD flags,
    FLATPTR start,
    FLATPTR width_or_end,
    DWORD height,
    DWORD pitch)
{
    const DWORD allowed_flags = (DWORD)(VMEMHEAP_LINEAR | VMEMHEAP_RECTANGULAR | VMEMHEAP_ALIGNMENT);
    DWORD is_lin = ((flags & (DWORD)VMEMHEAP_LINEAR) != 0u) ? 1u : 0u;
    DWORD is_rect = ((flags & (DWORD)VMEMHEAP_RECTANGULAR) != 0u) ? 1u : 0u;
    G9VidMemHeap *h;

    if ((flags & ~allowed_flags) != 0u || (is_lin ^ is_rect) == 0u) {
        return NULL;
    }
    if (start == (FLATPTR)0) {
        return NULL;
    }

    if (is_lin != 0u) {
        DWORD span;
        DWORD total_size;
        LPVMEML init_node;

        if (width_or_end < start) {
            return NULL;
        }
        span = (DWORD)(width_or_end - start);
        if (span == 0xFFFFFFFFu) {
            return NULL;
        }
        total_size = span + 1u;

        if (vm_atomic_add(&g_vm_active_heaps, 1) > (LONG)G9VM_MAX_HEAPS) {
            (void)vm_atomic_add(&g_vm_active_heaps, -1);
            return NULL;
        }

        h = (G9VidMemHeap *)vm_alloc_zero((DWORD)sizeof(G9VidMemHeap));
        init_node = (LPVMEML)vm_alloc_zero((DWORD)sizeof(VMEML));
        if (h == NULL || init_node == NULL) {
            vm_free_mem(init_node);
            vm_free_mem(h);
            (void)vm_atomic_add(&g_vm_active_heaps, -1);
            return NULL;
        }

        init_node->next = NULL;
        init_node->ptr = start;
        init_node->size = total_size;
        init_node->bDiscardable = FALSE;

        h->pub.dwFlags = flags;
        h->pub.stride = 0u;
        h->pub.freeList = init_node;
        h->pub.allocList = NULL;
        h->pub.dwTotalSize = total_size;

        h->mode = (DWORD)VMEMHEAP_LINEAR;
        h->start = start;
        h->rect_w = 0u;
        h->rect_h = 0u;
        h->node_count = 1u;
        h->alloc_count = 0u;
        InitializeCriticalSection(&h->lock);
        h->magic = G9VM_MAGIC_HEAP;
        return &h->pub;
    } else {
        DWORD w = (DWORD)width_or_end;
        DWORD total_size;
        LPVMEMR free_sent;
        LPVMEMR alloc_sent;
        LPVMEMR init_rect;

        if (w == 0u || height == 0u || pitch == 0u || w > pitch ||
            w >= G9VM_RECT_MAX_W || height >= G9VM_RECT_MAX_H) {
            return NULL;
        }
        if (height > 0xFFFFFFFFu / pitch) {
            return NULL;
        }
        total_size = height * pitch;
        if (total_size == 0u || (DWORD)start > 0xFFFFFFFFu - (total_size - 1u)) {
            return NULL;
        }

        if (vm_atomic_add(&g_vm_active_heaps, 1) > (LONG)G9VM_MAX_HEAPS) {
            (void)vm_atomic_add(&g_vm_active_heaps, -1);
            return NULL;
        }

        h = (G9VidMemHeap *)vm_alloc_zero((DWORD)sizeof(G9VidMemHeap));
        free_sent = (LPVMEMR)vm_alloc_zero((DWORD)sizeof(VMEMR));
        alloc_sent = (LPVMEMR)vm_alloc_zero((DWORD)sizeof(VMEMR));
        init_rect = (LPVMEMR)vm_alloc_zero((DWORD)sizeof(VMEMR));
        if (h == NULL || free_sent == NULL || alloc_sent == NULL || init_rect == NULL) {
            vm_free_mem(init_rect);
            vm_free_mem(alloc_sent);
            vm_free_mem(free_sent);
            vm_free_mem(h);
            (void)vm_atomic_add(&g_vm_active_heaps, -1);
            return NULL;
        }

        free_sent->next = free_sent;
        free_sent->prev = free_sent;
        free_sent->size = G9VM_RECT_SENTINEL;
        free_sent->cx = G9VM_RECT_SENTINEL;
        free_sent->cy = G9VM_RECT_SENTINEL;

        alloc_sent->next = alloc_sent;
        alloc_sent->prev = alloc_sent;
        alloc_sent->size = G9VM_RECT_SENTINEL;

        h->pub.dwFlags = flags;
        h->pub.stride = pitch;
        h->pub.freeList = free_sent;
        h->pub.allocList = alloc_sent;
        h->pub.dwTotalSize = total_size;

        h->mode = (DWORD)VMEMHEAP_RECTANGULAR;
        h->start = start;
        h->rect_w = w;
        h->rect_h = height;
        h->node_count = 1u;
        h->alloc_count = 0u;

        vm_rect_fill_node(h, init_rect, free_sent, 0u, 0u, w, height, 1u);
        vm_rect_insert_before(free_sent, init_rect);

        InitializeCriticalSection(&h->lock);
        h->magic = G9VM_MAGIC_HEAP;
        return &h->pub;
    }
}

void WINAPI VidMemFini(LPVMEMHEAP pvmh) {
    G9VidMemHeap *h = vm_from_public(pvmh);
    if (h == NULL) {
        return;
    }

    EnterCriticalSection(&h->lock);
    h->magic = 0u;
    if (h->mode == (DWORD)VMEMHEAP_LINEAR) {
        vm_lin_fini(h);
    } else {
        vm_rect_fini(h);
    }
    h->node_count = 0u;
    h->alloc_count = 0u;
    LeaveCriticalSection(&h->lock);

    DeleteCriticalSection(&h->lock);
    vm_free_mem(h);
    (void)vm_atomic_add(&g_vm_active_heaps, -1);
}

FLATPTR WINAPI VidMemAlloc(LPVMEMHEAP pvmh, DWORD width, DWORD height) {
    G9VidMemHeap *h = vm_from_public(pvmh);
    if (h == NULL) {
        return (FLATPTR)0;
    }
    if (h->mode == (DWORD)VMEMHEAP_LINEAR) {
        return vm_lin_alloc(h, width, height);
    }
    return vm_rect_alloc(h, width, height);
}

void WINAPI VidMemFree(LPVMEMHEAP pvmh, FLATPTR ptr) {
    G9VidMemHeap *h = vm_from_public(pvmh);
    if (h == NULL) {
        return;
    }
    if (h->mode == (DWORD)VMEMHEAP_LINEAR) {
        vm_lin_free(h, ptr);
    } else {
        vm_rect_free(h, ptr);
    }
}

DWORD WINAPI VidMemAmountFree(LPVMEMHEAP pvmh) {
    G9VidMemHeap *h = vm_from_public(pvmh);
    if (h == NULL) {
        return 0u;
    }
    if (h->mode == (DWORD)VMEMHEAP_LINEAR) {
        return vm_lin_amount_free(h);
    }
    return vm_rect_amount_free(h);
}

DWORD WINAPI VidMemLargestFree(LPVMEMHEAP pvmh) {
    G9VidMemHeap *h = vm_from_public(pvmh);
    if (h == NULL) {
        return 0u;
    }
    if (h->mode == (DWORD)VMEMHEAP_LINEAR) {
        return vm_lin_largest_free(h);
    }
    /* Matches retail Win98 SE DDRAW.DLL (0xbaabf311): rectangular heaps return 0. */
    return 0u;
}
