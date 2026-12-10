/* SPDX-License-Identifier: MIT */
/*
 * wasm_libc.c — Freestanding C99 runtime for Descent 64 WebAssembly ROM patcher.
 *
 * Author: daevangelion
 * Implements strictly from docs/formats/gmbk-wasm-patcher.md.
 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Host JS Imports
 * ============================================================================ */

__attribute__((import_module("env"), import_name("wasm_log")))
extern void d64_wasm_log(const char *ptr, uint32_t len);

__attribute__((import_module("env"), import_name("wasm_abort")))
extern void d64_wasm_abort(int code);

/* ============================================================================
 * Dynamic Linear Memory Allocator (Segregated Free List + Coalescing + Reset)
 * ============================================================================ */

extern unsigned char __heap_base;

#define BLK_USED_FLAG  0x55534500u
#define BLK_FREE_FLAG  0x46524500u
#define BLK_GEN_MASK   0x000000FFu
#define BLK_HDR_SIZE   16u
#define NUM_BINS       26u
#define WASM_PAGE_SIZE 65536u
#define MAX_ALLOC_SIZE 0x1FE00000u

typedef struct wasm_blk {
    uint32_t size;
    uint32_t tag;
    struct wasm_blk *prev_phys;
    struct wasm_blk *next_phys;
} wasm_blk_t;

typedef struct wasm_free_node {
    wasm_blk_t *prev_free;
    wasm_blk_t *next_free;
} wasm_free_node_t;

static uintptr_t   g_heap_base = 0u;
static uintptr_t   g_heap_cur  = 0u;
static uintptr_t   g_heap_end  = 0u;
static uint32_t    g_heap_gen  = 1u;
static wasm_blk_t *g_tail      = NULL;
static wasm_blk_t *g_bins[NUM_BINS];

static void heap_init(void)
{
    if (g_heap_base == 0u) {
        g_heap_base = ((uintptr_t)&__heap_base + 15u) & ~(uintptr_t)15u;
        g_heap_cur  = g_heap_base;
    }
    g_heap_end = (uintptr_t)__builtin_wasm_memory_size(0) * WASM_PAGE_SIZE;
}

static uint32_t bin_index(uint32_t sz)
{
    uint32_t b = 0u;
    uint32_t lim = 32u;
    while (b + 1u < NUM_BINS && sz >= lim) {
        b++;
        lim <<= 1u;
    }
    return b;
}

static wasm_free_node_t *blk_node(wasm_blk_t *blk)
{
    return (wasm_free_node_t *)((uint8_t *)blk + BLK_HDR_SIZE);
}

static int blk_is_free(const wasm_blk_t *blk)
{
    return blk && blk->tag == (BLK_FREE_FLAG | g_heap_gen);
}

static int blk_is_used(const wasm_blk_t *blk)
{
    return blk && blk->tag == (BLK_USED_FLAG | g_heap_gen);
}

static void free_list_insert(wasm_blk_t *blk)
{
    uint32_t b = bin_index(blk->size);
    wasm_free_node_t *n = blk_node(blk);
    wasm_blk_t *head = g_bins[b];
    blk->tag = BLK_FREE_FLAG | g_heap_gen;
    n->prev_free = NULL;
    n->next_free = head;
    if (head)
        blk_node(head)->prev_free = blk;
    g_bins[b] = blk;
}

static void free_list_remove(wasm_blk_t *blk)
{
    uint32_t b = bin_index(blk->size);
    wasm_free_node_t *n = blk_node(blk);
    if (n->prev_free)
        blk_node(n->prev_free)->next_free = n->next_free;
    else
        g_bins[b] = n->next_free;
    if (n->next_free)
        blk_node(n->next_free)->prev_free = n->prev_free;
    n->prev_free = NULL;
    n->next_free = NULL;
}

static int heap_ensure(uintptr_t needed_end)
{
    if (needed_end <= g_heap_end)
        return 0;
    uintptr_t diff = needed_end - g_heap_end;
    size_t pages = (size_t)((diff + WASM_PAGE_SIZE - 1u) / WASM_PAGE_SIZE);
    if (pages < 16u)
        pages = 16u; /* Grow by at least 1 MiB at a time */
    if (__builtin_wasm_memory_grow(0, pages) == (size_t)-1) {
        /* Retry with exact page count near max-memory ceiling */
        pages = (size_t)((diff + WASM_PAGE_SIZE - 1u) / WASM_PAGE_SIZE);
        if (__builtin_wasm_memory_grow(0, pages) == (size_t)-1)
            return -1;
    }
    g_heap_end = (uintptr_t)__builtin_wasm_memory_size(0) * WASM_PAGE_SIZE;
    return (needed_end <= g_heap_end) ? 0 : -1;
}

void wasm_heap_reset(void)
{
    heap_init();
    for (uint32_t i = 0u; i < NUM_BINS; ++i)
        g_bins[i] = NULL;
    g_tail = NULL;
    g_heap_cur = g_heap_base;
    g_heap_gen = (g_heap_gen + 1u) & BLK_GEN_MASK;
    if (g_heap_gen == 0u)
        g_heap_gen = 1u;
}

void *malloc(size_t size)
{
    heap_init();
    if (size == 0u)
        size = 1u;
    if (size > MAX_ALLOC_SIZE)
        return NULL;

    uint32_t need = ((uint32_t)size + 15u) & ~15u;
    uint32_t start_bin = bin_index(need);

    wasm_blk_t *found = NULL;
    /* Search exact size-class bin first (bounded scan) */
    uint32_t steps = 0u;
    for (wasm_blk_t *it = g_bins[start_bin]; it && steps < 64u; it = blk_node(it)->next_free, ++steps) {
        if (it->size >= need) {
            found = it;
            break;
        }
    }
    /* Any block in a larger bin is guaranteed >= need */
    if (!found) {
        for (uint32_t b = start_bin + 1u; b < NUM_BINS; ++b) {
            if (g_bins[b]) {
                found = g_bins[b];
                break;
            }
        }
    }

    if (found) {
        free_list_remove(found);
        if (found->size >= need + BLK_HDR_SIZE + 16u) {
            wasm_blk_t *rem = (wasm_blk_t *)((uint8_t *)found + BLK_HDR_SIZE + need);
            rem->size = found->size - need - BLK_HDR_SIZE;
            rem->prev_phys = found;
            rem->next_phys = found->next_phys;
            if (found->next_phys)
                found->next_phys->prev_phys = rem;
            else
                g_tail = rem;
            found->next_phys = rem;
            found->size = need;
            free_list_insert(rem);
        }
        found->tag = BLK_USED_FLAG | g_heap_gen;
        return (uint8_t *)found + BLK_HDR_SIZE;
    }

    /* Allocate fresh block at top of linear heap */
    uintptr_t blk_addr = g_heap_cur;
    uintptr_t new_cur  = blk_addr + BLK_HDR_SIZE + (uintptr_t)need;
    if (new_cur < blk_addr || heap_ensure(new_cur) != 0)
        return NULL;

    wasm_blk_t *blk = (wasm_blk_t *)blk_addr;
    blk->size = need;
    blk->tag  = BLK_USED_FLAG | g_heap_gen;
    blk->prev_phys = g_tail;
    blk->next_phys = NULL;
    if (g_tail)
        g_tail->next_phys = blk;
    g_tail = blk;
    g_heap_cur = new_cur;
    return (uint8_t *)blk + BLK_HDR_SIZE;
}

void *calloc(size_t nmemb, size_t size)
{
    if (nmemb != 0u && size > MAX_ALLOC_SIZE / nmemb)
        return NULL;
    size_t total = nmemb * size;
    void *p = malloc(total);
    if (p)
        memset(p, 0, total);
    return p;
}

void free(void *ptr)
{
    if (!ptr)
        return;
    uintptr_t addr = (uintptr_t)ptr;
    if (addr < g_heap_base + BLK_HDR_SIZE || addr >= g_heap_cur || (addr & 15u) != 0u)
        return;

    wasm_blk_t *blk = (wasm_blk_t *)(addr - BLK_HDR_SIZE);
    if (!blk_is_used(blk))
        return;

    /* Coalesce with next physical block if free */
    if (blk->next_phys && blk_is_free(blk->next_phys)) {
        wasm_blk_t *nxt = blk->next_phys;
        free_list_remove(nxt);
        blk->size += BLK_HDR_SIZE + nxt->size;
        blk->next_phys = nxt->next_phys;
        if (nxt->next_phys)
            nxt->next_phys->prev_phys = blk;
        else
            g_tail = blk;
    }

    /* Coalesce with previous physical block if free */
    if (blk->prev_phys && blk_is_free(blk->prev_phys)) {
        wasm_blk_t *prv = blk->prev_phys;
        free_list_remove(prv);
        prv->size += BLK_HDR_SIZE + blk->size;
        prv->next_phys = blk->next_phys;
        if (blk->next_phys)
            blk->next_phys->prev_phys = prv;
        else
            g_tail = prv;
        blk = prv;
    }

    /* If block touches the top of heap, immediately reclaim space */
    if (blk == g_tail) {
        g_tail = blk->prev_phys;
        if (g_tail)
            g_tail->next_phys = NULL;
        blk->tag = 0u;
        g_heap_cur = (uintptr_t)blk;
        return;
    }

    free_list_insert(blk);
}

void *realloc(void *ptr, size_t size)
{
    if (!ptr)
        return malloc(size);
    if (size == 0u) {
        free(ptr);
        return NULL;
    }
    if (size > MAX_ALLOC_SIZE)
        return NULL;

    uintptr_t addr = (uintptr_t)ptr;
    if (addr < g_heap_base + BLK_HDR_SIZE || addr >= g_heap_cur || (addr & 15u) != 0u)
        return NULL;

    wasm_blk_t *blk = (wasm_blk_t *)(addr - BLK_HDR_SIZE);
    if (!blk_is_used(blk))
        return NULL;

    uint32_t need = ((uint32_t)size + 15u) & ~15u;
    if (blk->size >= need)
        return ptr;

    /* Try growing in place if at top of heap */
    if (blk == g_tail) {
        uintptr_t new_cur = (uintptr_t)blk + BLK_HDR_SIZE + (uintptr_t)need;
        if (new_cur >= (uintptr_t)blk && heap_ensure(new_cur) == 0) {
            blk->size = need;
            g_heap_cur = new_cur;
            return ptr;
        }
    }

    /* Try absorbing next physical block if it is free and large enough */
    if (blk->next_phys && blk_is_free(blk->next_phys) &&
        blk->size + BLK_HDR_SIZE + blk->next_phys->size >= need) {
        wasm_blk_t *nxt = blk->next_phys;
        free_list_remove(nxt);
        blk->size += BLK_HDR_SIZE + nxt->size;
        blk->next_phys = nxt->next_phys;
        if (nxt->next_phys)
            nxt->next_phys->prev_phys = blk;
        else
            g_tail = blk;
        if (blk->size >= need + BLK_HDR_SIZE + 16u) {
            wasm_blk_t *rem = (wasm_blk_t *)((uint8_t *)blk + BLK_HDR_SIZE + need);
            rem->size = blk->size - need - BLK_HDR_SIZE;
            rem->prev_phys = blk;
            rem->next_phys = blk->next_phys;
            if (blk->next_phys)
                blk->next_phys->prev_phys = rem;
            else
                g_tail = rem;
            blk->next_phys = rem;
            blk->size = need;
            free_list_insert(rem);
        }
        return ptr;
    }

    void *np = malloc(size);
    if (!np)
        return NULL;
    memcpy(np, ptr, blk->size);
    free(ptr);
    return np;
}

/* ============================================================================
 * Memory & String Functions
 * ============================================================================ */

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n >= 4u && (((uintptr_t)d | (uintptr_t)s) & 3u) == 0u) {
        *(uint32_t *)d = *(const uint32_t *)s;
        d += 4u;
        s += 4u;
        n -= 4u;
    }
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0u)
        return dst;
    if (d < s) {
        while (n--)
            *d++ = *s++;
    } else {
        d += n;
        s += n;
        while (n--)
            *--d = *--s;
    }
    return dst;
}

void *memset(void *s, int c, size_t n)
{
    uint8_t *p = (uint8_t *)s;
    uint8_t b = (uint8_t)c;
    if (n >= 16u) {
        while (n > 0u && ((uintptr_t)p & 3u) != 0u) {
            *p++ = b;
            n--;
        }
        uint32_t w = (uint32_t)b | ((uint32_t)b << 8) | ((uint32_t)b << 16) | ((uint32_t)b << 24);
        while (n >= 4u) {
            *(uint32_t *)p = w;
            p += 4u;
            n -= 4u;
        }
    }
    while (n--)
        *p++ = b;
    return s;
}

int memcmp(const void *s1, const void *s2, size_t n)
{
    const uint8_t *a = (const uint8_t *)s1;
    const uint8_t *b = (const uint8_t *)s2;
    for (size_t i = 0u; i < n; ++i) {
        if (a[i] != b[i])
            return (int)a[i] - (int)b[i];
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const uint8_t *p = (const uint8_t *)s;
    uint8_t ch = (uint8_t)c;
    for (size_t i = 0u; i < n; ++i) {
        if (p[i] == ch)
            return (void *)(p + i);
    }
    return NULL;
}

size_t strlen(const char *s)
{
    size_t n = 0u;
    while (s[n])
        n++;
    return n;
}

size_t strnlen(const char *s, size_t maxlen)
{
    size_t n = 0u;
    while (n < maxlen && s[n])
        n++;
    return n;
}

int strcmp(const char *s1, const char *s2)
{
    while (*s1 && *s1 == *s2) {
        s1++;
        s2++;
    }
    return (int)(unsigned char)*s1 - (int)(unsigned char)*s2;
}

int strncmp(const char *s1, const char *s2, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        unsigned char a = (unsigned char)s1[i];
        unsigned char b = (unsigned char)s2[i];
        if (a != b || a == 0u)
            return (int)a - (int)b;
    }
    return 0;
}

int strcasecmp(const char *s1, const char *s2)
{
    while (*s1 && tolower((unsigned char)*s1) == tolower((unsigned char)*s2)) {
        s1++;
        s2++;
    }
    return tolower((unsigned char)*s1) - tolower((unsigned char)*s2);
}

int strncasecmp(const char *s1, const char *s2, size_t n)
{
    for (size_t i = 0u; i < n; ++i) {
        int a = tolower((unsigned char)s1[i]);
        int b = tolower((unsigned char)s2[i]);
        if (a != b || a == 0)
            return a - b;
    }
    return 0;
}

char *strcpy(char *dst, const char *src)
{
    char *r = dst;
    while ((*dst++ = *src++) != '\0') {}
    return r;
}

char *strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0u;
    for (; i < n && src[i] != '\0'; ++i)
        dst[i] = src[i];
    for (; i < n; ++i)
        dst[i] = '\0';
    return dst;
}

char *strcat(char *dst, const char *src)
{
    char *p = dst + strlen(dst);
    while ((*p++ = *src++) != '\0') {}
    return dst;
}

char *strncat(char *dst, const char *src, size_t n)
{
    char *p = dst + strlen(dst);
    size_t i = 0u;
    while (i < n && src[i] != '\0') {
        *p++ = src[i++];
    }
    *p = '\0';
    return dst;
}

char *strchr(const char *s, int c)
{
    char ch = (char)c;
    while (*s) {
        if (*s == ch)
            return (char *)s;
        s++;
    }
    return (ch == '\0') ? (char *)s : NULL;
}

char *strrchr(const char *s, int c)
{
    char ch = (char)c;
    const char *last = NULL;
    while (*s) {
        if (*s == ch)
            last = s;
        s++;
    }
    return (ch == '\0') ? (char *)s : (char *)last;
}

char *strstr(const char *haystack, const char *needle)
{
    if (!needle[0])
        return (char *)haystack;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        if (*p == needle[0] && strncmp(p, needle, nlen) == 0)
            return (char *)p;
    }
    return NULL;
}

/* ============================================================================
 * ctype Functions
 * ============================================================================ */

int isspace(int c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

int isdigit(int c)
{
    return c >= '0' && c <= '9';
}

int isxdigit(int c)
{
    return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int isupper(int c)
{
    return c >= 'A' && c <= 'Z';
}

int islower(int c)
{
    return c >= 'a' && c <= 'z';
}

int isalpha(int c)
{
    return isupper(c) || islower(c);
}

int isalnum(int c)
{
    return isalpha(c) || isdigit(c);
}

int isprint(int c)
{
    return c >= 0x20 && c <= 0x7E;
}

int tolower(int c)
{
    return isupper(c) ? (c + ('a' - 'A')) : c;
}

int toupper(int c)
{
    return islower(c) ? (c - ('a' - 'A')) : c;
}

/* ============================================================================
 * Number Parsing & Sorting (stdlib)
 * ============================================================================ */

int abs(int j)
{
    return j < 0 ? -j : j;
}

long labs(long j)
{
    return j < 0 ? -j : j;
}

static int digit_val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
    return -1;
}

unsigned long strtoul(const char *nptr, char **endptr, int base)
{
    const char *p = nptr;
    while (isspace((unsigned char)*p))
        p++;

    int neg = 0;
    if (*p == '-') {
        neg = 1;
        p++;
    } else if (*p == '+') {
        p++;
    }

    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            base = 16;
            p += 2;
        } else if (p[0] == '0') {
            base = 8;
        } else {
            base = 10;
        }
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
    }

    unsigned long acc = 0u;
    const char *start = p;
    for (;;) {
        int d = digit_val((unsigned char)*p);
        if (d < 0 || d >= base)
            break;
        acc = acc * (unsigned long)base + (unsigned long)d;
        p++;
    }

    if (endptr)
        *endptr = (char *)((p == start) ? nptr : p);
    return neg ? (unsigned long)(-(long)acc) : acc;
}

long strtol(const char *nptr, char **endptr, int base)
{
    const char *p = nptr;
    while (isspace((unsigned char)*p))
        p++;

    int neg = 0;
    if (*p == '-') {
        neg = 1;
        p++;
    } else if (*p == '+') {
        p++;
    }

    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            base = 16;
            p += 2;
        } else if (p[0] == '0') {
            base = 8;
        } else {
            base = 10;
        }
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
    }

    unsigned long acc = 0u;
    const char *start = p;
    for (;;) {
        int d = digit_val((unsigned char)*p);
        if (d < 0 || d >= base)
            break;
        acc = acc * (unsigned long)base + (unsigned long)d;
        p++;
    }

    if (endptr)
        *endptr = (char *)((p == start) ? nptr : p);
    return neg ? -(long)acc : (long)acc;
}

double strtod(const char *nptr, char **endptr)
{
    const char *p = nptr;
    while (isspace((unsigned char)*p))
        p++;

    int neg = 0;
    if (*p == '-') {
        neg = 1;
        p++;
    } else if (*p == '+') {
        p++;
    }

    double val = 0.0;
    int any = 0;
    while (isdigit((unsigned char)*p)) {
        val = val * 10.0 + (double)(*p - '0');
        p++;
        any = 1;
    }

    if (*p == '.') {
        p++;
        double scale = 0.1;
        while (isdigit((unsigned char)*p)) {
            val += (double)(*p - '0') * scale;
            scale *= 0.1;
            p++;
            any = 1;
        }
    }

    if (!any) {
        if (endptr)
            *endptr = (char *)nptr;
        return 0.0;
    }

    if (*p == 'e' || *p == 'E') {
        const char *ep = p + 1;
        int eneg = 0;
        if (*ep == '-') {
            eneg = 1;
            ep++;
        } else if (*ep == '+') {
            ep++;
        }
        int eany = 0;
        int exp_val = 0;
        while (isdigit((unsigned char)*ep)) {
            if (exp_val < 1000)
                exp_val = exp_val * 10 + (*ep - '0');
            ep++;
            eany = 1;
        }
        if (eany) {
            p = ep;
            double p10 = 1.0;
            double b = 10.0;
            int e = exp_val;
            while (e > 0) {
                if (e & 1) p10 *= b;
                b *= b;
                e >>= 1;
            }
            val = eneg ? (val / p10) : (val * p10);
        }
    }

    if (endptr)
        *endptr = (char *)p;
    return neg ? -val : val;
}

int atoi(const char *nptr)
{
    return (int)strtol(nptr, NULL, 10);
}

long atol(const char *nptr)
{
    return strtol(nptr, NULL, 10);
}

double atof(const char *nptr)
{
    return strtod(nptr, NULL);
}

static void swap_bytes(uint8_t *a, uint8_t *b, size_t sz)
{
    for (size_t i = 0u; i < sz; ++i) {
        uint8_t t = a[i];
        a[i] = b[i];
        b[i] = t;
    }
}

/* Guaranteed O(N log N), O(1) stack iterative heapsort */
void qsort(void *base, size_t nmemb, size_t size,
           int (*compar)(const void *, const void *))
{
    if (!base || nmemb < 2u || size == 0u || !compar)
        return;
    uint8_t *arr = (uint8_t *)base;

    /* Build max-heap */
    for (size_t start = nmemb / 2u; start > 0u; ) {
        start--;
        size_t root = start;
        for (;;) {
            size_t child = root * 2u + 1u;
            if (child >= nmemb)
                break;
            if (child + 1u < nmemb &&
                compar(arr + child * size, arr + (child + 1u) * size) < 0) {
                child++;
            }
            if (compar(arr + root * size, arr + child * size) < 0) {
                swap_bytes(arr + root * size, arr + child * size, size);
                root = child;
            } else {
                break;
            }
        }
    }

    /* Extract elements */
    for (size_t end = nmemb - 1u; end > 0u; --end) {
        swap_bytes(arr, arr + end * size, size);
        size_t root = 0u;
        for (;;) {
            size_t child = root * 2u + 1u;
            if (child >= end)
                break;
            if (child + 1u < end &&
                compar(arr + child * size, arr + (child + 1u) * size) < 0) {
                child++;
            }
            if (compar(arr + root * size, arr + child * size) < 0) {
                swap_bytes(arr + root * size, arr + child * size, size);
                root = child;
            } else {
                break;
            }
        }
    }
}

const char *getenv(const char *name)
{
    (void)name;
    return NULL;
}

void exit(int status)
{
    d64_wasm_abort(status);
    __builtin_trap();
}

void abort(void)
{
    d64_wasm_abort(1);
    __builtin_trap();
}

/* ============================================================================
 * Formatting & Logging (stdio)
 * ============================================================================ */

struct d64_wasm_file {
    int fd;
};

static struct d64_wasm_file g_stdout_file = { 1 };
static struct d64_wasm_file g_stderr_file = { 2 };

FILE *stdout = &g_stdout_file;
FILE *stderr = &g_stderr_file;

typedef struct {
    char  *buf;
    size_t cap;
    size_t pos;
} fmt_out_t;

static void fmt_putc(fmt_out_t *o, char c)
{
    if (o->buf && o->pos + 1u < o->cap)
        o->buf[o->pos] = c;
    o->pos++;
}

static void fmt_puts_pad(fmt_out_t *o, const char *s, size_t len, int width, int left, char pad)
{
    int pad_n = (width > (int)len) ? (width - (int)len) : 0;
    if (!left) {
        for (int i = 0; i < pad_n; ++i)
            fmt_putc(o, pad);
    }
    for (size_t i = 0u; i < len; ++i)
        fmt_putc(o, s[i]);
    if (left) {
        for (int i = 0; i < pad_n; ++i)
            fmt_putc(o, ' ');
    }
}

static void fmt_uint(fmt_out_t *o, uint64_t val, unsigned base, int upper,
                     int neg, int width, int left, int zero_pad, int prec)
{
    char tmp[64];
    size_t n = 0u;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    if (val == 0u && prec != 0) {
        tmp[n++] = '0';
    } else {
        while (val > 0u) {
            tmp[n++] = digits[val % base];
            val /= base;
        }
    }
    while ((int)n < prec && n < sizeof(tmp) - 1u)
        tmp[n++] = '0';

    char out[72];
    size_t k = 0u;
    if (neg)
        out[k++] = '-';
    for (size_t i = 0u; i < n; ++i)
        out[k++] = tmp[n - 1u - i];

    if (!left && zero_pad && prec < 0 && neg && width > (int)k) {
        fmt_putc(o, '-');
        for (int i = 0; i < width - (int)k; ++i)
            fmt_putc(o, '0');
        for (size_t i = 1u; i < k; ++i)
            fmt_putc(o, out[i]);
        return;
    }

    char pad = (zero_pad && prec < 0 && !left) ? '0' : ' ';
    fmt_puts_pad(o, out, k, width, left, pad);
}

static void fmt_float(fmt_out_t *o, double val, int width, int left, int zero_pad, int prec)
{
    if (prec < 0)
        prec = 6;
    if (prec > 9)
        prec = 9;

    if (isnan(val)) {
        fmt_puts_pad(o, "nan", 3u, width, left, ' ');
        return;
    }
    int neg = 0;
    if (val < 0.0) {
        neg = 1;
        val = -val;
    }
    if (isinf(val)) {
        fmt_puts_pad(o, neg ? "-inf" : "inf", neg ? 4u : 3u, width, left, ' ');
        return;
    }

    uint64_t scale = 1u;
    for (int i = 0; i < prec; ++i)
        scale *= 10u;

    double scaled = val * (double)scale + 0.5;
    uint64_t rounded = (uint64_t)scaled;
    uint64_t ipart = rounded / scale;
    uint64_t fpart = rounded % scale;

    char itmp[32];
    size_t in = 0u;
    if (ipart == 0u) {
        itmp[in++] = '0';
    } else {
        while (ipart > 0u && in < sizeof(itmp)) {
            itmp[in++] = (char)('0' + (ipart % 10u));
            ipart /= 10u;
        }
    }

    char out[64];
    size_t k = 0u;
    if (neg)
        out[k++] = '-';
    for (size_t i = 0u; i < in; ++i)
        out[k++] = itmp[in - 1u - i];
    if (prec > 0) {
        out[k++] = '.';
        char ftmp[16];
        for (int i = prec - 1; i >= 0; --i) {
            ftmp[i] = (char)('0' + (fpart % 10u));
            fpart /= 10u;
        }
        for (int i = 0; i < prec; ++i)
            out[k++] = ftmp[i];
    }

    char pad = (zero_pad && !left) ? '0' : ' ';
    fmt_puts_pad(o, out, k, width, left, pad);
}

int vsnprintf(char *str, size_t size, const char *fmt, va_list ap)
{
    fmt_out_t o;
    o.buf = str;
    o.cap = size;
    o.pos = 0u;

    const char *p = fmt;
    while (*p) {
        if (*p != '%') {
            fmt_putc(&o, *p++);
            continue;
        }
        p++;
        if (*p == '%') {
            fmt_putc(&o, '%');
            p++;
            continue;
        }

        int left = 0;
        int zero_pad = 0;
        while (*p == '-' || *p == '0' || *p == '+' || *p == ' ') {
            if (*p == '-') left = 1;
            if (*p == '0') zero_pad = 1;
            p++;
        }

        int width = 0;
        if (*p == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            p++;
        } else {
            while (isdigit((unsigned char)*p)) {
                width = width * 10 + (*p - '0');
                p++;
            }
        }

        int prec = -1;
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') {
                prec = va_arg(ap, int);
                p++;
            } else {
                while (isdigit((unsigned char)*p)) {
                    prec = prec * 10 + (*p - '0');
                    p++;
                }
            }
        }

        int len_mod = 0; /* 0=int, 1=long, 2=long long, 3=size_t */
        if (*p == 'l') {
            p++;
            len_mod = 1;
            if (*p == 'l') {
                p++;
                len_mod = 2;
            }
        } else if (*p == 'z') {
            p++;
            len_mod = 3;
        } else if (*p == 'h') {
            p++;
            if (*p == 'h') p++;
        }

        char spec = *p ? *p++ : '\0';
        switch (spec) {
        case 'd':
        case 'i': {
            int64_t v = 0;
            if (len_mod == 2) v = va_arg(ap, long long);
            else if (len_mod == 1) v = va_arg(ap, long);
            else if (len_mod == 3) v = (int64_t)va_arg(ap, ptrdiff_t);
            else v = va_arg(ap, int);
            int neg = (v < 0);
            uint64_t uv = neg ? (uint64_t)(-(v + 1)) + 1u : (uint64_t)v;
            fmt_uint(&o, uv, 10u, 0, neg, width, left, zero_pad, prec);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            uint64_t v = 0u;
            if (len_mod == 2) v = va_arg(ap, unsigned long long);
            else if (len_mod == 1) v = va_arg(ap, unsigned long);
            else if (len_mod == 3) v = (uint64_t)va_arg(ap, size_t);
            else v = va_arg(ap, unsigned int);
            unsigned base = (spec == 'u') ? 10u : 16u;
            fmt_uint(&o, v, base, (spec == 'X'), 0, width, left, zero_pad, prec);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            fmt_putc(&o, '0');
            fmt_putc(&o, 'x');
            fmt_uint(&o, (uint64_t)v, 16u, 0, 0, width > 2 ? width - 2 : 0, left, 1, prec);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t slen = (prec >= 0) ? strnlen(s, (size_t)prec) : strlen(s);
            fmt_puts_pad(&o, s, slen, width, left, ' ');
            break;
        }
        case 'c': {
            char ch = (char)va_arg(ap, int);
            fmt_puts_pad(&o, &ch, 1u, width, left, ' ');
            break;
        }
        case 'f':
        case 'F':
        case 'g':
        case 'G': {
            double v = va_arg(ap, double);
            fmt_float(&o, v, width, left, zero_pad, prec);
            break;
        }
        default:
            if (spec)
                fmt_putc(&o, spec);
            break;
        }
    }

    if (o.buf && o.cap > 0u) {
        size_t term = (o.pos < o.cap) ? o.pos : (o.cap - 1u);
        o.buf[term] = '\0';
    }
    return (int)o.pos;
}

int snprintf(char *str, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(str, size, fmt, ap);
    va_end(ap);
    return r;
}

int vfprintf(FILE *stream, const char *fmt, va_list ap)
{
    (void)stream;
    char buf[1024];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n > 0) {
        uint32_t out_len = ((size_t)n < sizeof(buf)) ? (uint32_t)n : (uint32_t)(sizeof(buf) - 1u);
        d64_wasm_log(buf, out_len);
    }
    return n;
}

int vprintf(const char *fmt, va_list ap)
{
    return vfprintf(stdout, fmt, ap);
}

int fprintf(FILE *stream, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stream, fmt, ap);
    va_end(ap);
    return r;
}

int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

int puts(const char *s)
{
    return printf("%s\n", s ? s : "");
}

int putchar(int c)
{
    char ch = (char)c;
    d64_wasm_log(&ch, 1u);
    return (unsigned char)ch;
}

/* ============================================================================
 * Pure C99 Math Library
 * ============================================================================ */

double fabs(double x)
{
    return __builtin_fabs(x);
}

float fabsf(float x)
{
    return __builtin_fabsf(x);
}

double floor(double x)
{
    return __builtin_floor(x);
}

float floorf(float x)
{
    return __builtin_floorf(x);
}

double ceil(double x)
{
    return __builtin_ceil(x);
}

float ceilf(float x)
{
    return __builtin_ceilf(x);
}

double round(double x)
{
    return (x >= 0.0) ? floor(x + 0.5) : ceil(x - 0.5);
}

float roundf(float x)
{
    return (x >= 0.0f) ? floorf(x + 0.5f) : ceilf(x - 0.5f);
}

long lround(double x)
{
    return (long)round(x);
}

long long llround(double x)
{
    return (long long)round(x);
}

double fmod(double x, double y)
{
    if (y == 0.0 || isnan(x) || isnan(y) || isinf(x))
        return (double)NAN;
    double q = x / y;
    double qi = (q >= 0.0) ? floor(q) : ceil(q);
    return x - qi * y;
}

double sqrt(double x)
{
    return __builtin_sqrt(x);
}

float sqrtf(float x)
{
    return __builtin_sqrtf(x);
}

/* Range-reduced sin/cos using 13th/12th-degree polynomials (< 1e-13 max error) */
static double sin_kernel(double x)
{
    double x2 = x * x;
    return x * (1.0 + x2 * (-1.0 / 6.0
              + x2 * (1.0 / 120.0
              + x2 * (-1.0 / 5040.0
              + x2 * (1.0 / 362880.0
              + x2 * (-1.0 / 39916800.0
              + x2 * (1.0 / 6227020800.0)))))));
}

static double cos_kernel(double x)
{
    double x2 = x * x;
    return 1.0 + x2 * (-0.5
               + x2 * (1.0 / 24.0
               + x2 * (-1.0 / 720.0
               + x2 * (1.0 / 40320.0
               + x2 * (-1.0 / 3628800.0
               + x2 * (1.0 / 479001600.0))))));
}

double sin(double x)
{
    if (isnan(x) || isinf(x))
        return (double)NAN;
    const double inv_half_pi = 0.63661977236758134308;
    const double half_pi_hi  = 1.57079632673412561417;
    const double half_pi_lo  = 6.07710050650619224932e-11;
    double kf = floor(x * inv_half_pi + 0.5);
    int64_t k = (int64_t)kf;
    double r = (x - kf * half_pi_hi) - kf * half_pi_lo;
    switch (k & 3) {
    case 0:  return  sin_kernel(r);
    case 1:  return  cos_kernel(r);
    case 2:  return -sin_kernel(r);
    default: return -cos_kernel(r);
    }
}

float sinf(float x)
{
    return (float)sin((double)x);
}

double cos(double x)
{
    if (isnan(x) || isinf(x))
        return (double)NAN;
    const double inv_half_pi = 0.63661977236758134308;
    const double half_pi_hi  = 1.57079632673412561417;
    const double half_pi_lo  = 6.07710050650619224932e-11;
    double kf = floor(x * inv_half_pi + 0.5);
    int64_t k = (int64_t)kf;
    double r = (x - kf * half_pi_hi) - kf * half_pi_lo;
    switch (k & 3) {
    case 0:  return  cos_kernel(r);
    case 1:  return -sin_kernel(r);
    case 2:  return -cos_kernel(r);
    default: return  sin_kernel(r);
    }
}

float cosf(float x)
{
    return (float)cos((double)x);
}

double tan(double x)
{
    return sin(x) / cos(x);
}

double atan(double x)
{
    if (isnan(x))
        return x;
    int neg = 0;
    if (x < 0.0) {
        neg = 1;
        x = -x;
    }
    int inv = 0;
    if (x > 1.0) {
        inv = 1;
        x = 1.0 / x;
    }
    int shifted = 0;
    const double tan_pi_12 = 0.26794919243112270647;
    const double pi_6      = 0.52359877559829887308;
    const double sqrt3     = 1.73205080756887729353;
    if (x > tan_pi_12) {
        shifted = 1;
        x = (x * sqrt3 - 1.0) / (sqrt3 + x);
    }
    double x2 = x * x;
    double res = x * (1.0 + x2 * (-1.0 / 3.0
                    + x2 * (1.0 / 5.0
                    + x2 * (-1.0 / 7.0
                    + x2 * (1.0 / 9.0
                    + x2 * (-1.0 / 11.0
                    + x2 * (1.0 / 13.0)))))));
    if (shifted)
        res += pi_6;
    if (inv)
        res = (M_PI * 0.5) - res;
    return neg ? -res : res;
}

double atan2(double y, double x)
{
    if (x > 0.0)
        return atan(y / x);
    if (x < 0.0)
        return (y >= 0.0) ? (atan(y / x) + M_PI) : (atan(y / x) - M_PI);
    if (y > 0.0)
        return M_PI * 0.5;
    if (y < 0.0)
        return -M_PI * 0.5;
    return 0.0;
}

double exp(double x)
{
    if (isnan(x))
        return x;
    if (x > 709.78)
        return HUGE_VAL;
    if (x < -745.0)
        return 0.0;

    const double inv_ln2 = 1.44269504088896340736;
    const double ln2_hi  = 0.69314718036912381649;
    const double ln2_lo  = 1.90821492927058770002e-10;

    double kf = floor(x * inv_ln2 + 0.5);
    int k = (int)kf;
    double r = (x - kf * ln2_hi) - kf * ln2_lo;

    /* 12-term Taylor series for exp(r) on |r| <= ln(2)/2 */
    double poly = 1.0 + r * (1.0 + r * (0.5
                      + r * (1.0 / 6.0
                      + r * (1.0 / 24.0
                      + r * (1.0 / 120.0
                      + r * (1.0 / 720.0
                      + r * (1.0 / 5040.0
                      + r * (1.0 / 40320.0
                      + r * (1.0 / 362880.0
                      + r * (1.0 / 3628800.0
                      + r * (1.0 / 39916800.0)))))))))));

    union { double d; uint64_t u; } scale;
    if (k < -1022) {
        scale.u = (uint64_t)(k + 1022 + 1023) << 52;
        poly *= scale.d;
        scale.u = (uint64_t)(1023 - 1022) << 52;
        return poly * scale.d;
    }
    scale.u = (uint64_t)(k + 1023) << 52;
    return poly * scale.d;
}

float expf(float x)
{
    return (float)exp((double)x);
}

double log(double x)
{
    if (isnan(x) || x < 0.0)
        return (double)NAN;
    if (x == 0.0)
        return -HUGE_VAL;
    if (isinf(x))
        return HUGE_VAL;

    union { double d; uint64_t u; } v;
    v.d = x;
    int e = (int)((v.u >> 52) & 0x7FFu) - 1023;
    v.u = (v.u & 0x000FFFFFFFFFFFFFULL) | (1023ULL << 52);
    double m = v.d;

    /* Shift m into [sqrt(0.5), sqrt(2)] for fast convergence */
    if (m > 1.41421356237309504880) {
        m *= 0.5;
        e += 1;
    }

    double u = (m - 1.0) / (m + 1.0);
    double u2 = u * u;
    double ln_m = 2.0 * u * (1.0 + u2 * (1.0 / 3.0
                           + u2 * (1.0 / 5.0
                           + u2 * (1.0 / 7.0
                           + u2 * (1.0 / 9.0
                           + u2 * (1.0 / 11.0
                           + u2 * (1.0 / 13.0
                           + u2 * (1.0 / 15.0))))))));

    const double ln2 = 0.69314718055994530942;
    return ln_m + (double)e * ln2;
}

float logf(float x)
{
    return (float)log((double)x);
}

double pow(double x, double y)
{
    if (y == 0.0)
        return 1.0;
    if (isnan(x) || isnan(y))
        return (double)NAN;
    if (x == 1.0)
        return 1.0;
    if (x == 0.0)
        return (y > 0.0) ? 0.0 : HUGE_VAL;

    /* Fast exact path for small integer exponents */
    double yi = floor(y);
    if (yi == y && fabs(y) <= 1048576.0) {
        int neg = (y < 0.0);
        uint32_t e = (uint32_t)(neg ? -yi : yi);
        double res = 1.0;
        double base = x;
        while (e > 0u) {
            if (e & 1u) res *= base;
            base *= base;
            e >>= 1u;
        }
        return neg ? (1.0 / res) : res;
    }

    if (x < 0.0)
        return (double)NAN;
    return exp(y * log(x));
}

float powf(float x, float y)
{
    return (float)pow((double)x, (double)y);
}
