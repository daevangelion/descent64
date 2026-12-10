/* SPDX-License-Identifier: MIT */
/* Ported from MIT build64/tr64.
 * Routes boot-time libdragon allocations into libheap/gpu/audio slot pools,
 * then freezes permanently via sys_heap_freeze() so runtime heap use is fatal. */
#include <libdragon.h>
#include <malloc.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "d64/mem.h"
#include "engine/core/log.h"
#include "engine/core/sys.h"
#include "engine/mem/pool.h"
#include "plat/n64/heap.h"

#define SLOT 16u
#define WORDS(bytes) (((bytes) / SLOT + 31u) / 32u)
#define MAGIC 0x64363468u

typedef struct {
    uint32_t magic;
    uint32_t base;
    uint32_t slots;
    uint32_t size;
} header_t;

_Static_assert(sizeof(header_t) == 16, "library allocation header size");

typedef struct {
    int pool;
    const char *name;
    mem_slots_t slots;
    uint32_t *bits;
    uint32_t words;
    uint32_t calls;
    uint32_t post;
    int initialized;
} owner_t;

static uint32_t lib_bits[WORDS(D64_BYTES_libheap)];
static uint32_t gpu_bits[WORDS(D64_BYTES_gpu)];
static uint32_t audio_bits[WORDS(D64_BYTES_audio)];

static owner_t owners[] = {
    { D64_MEM_libheap, "libheap", { 0 }, lib_bits,   WORDS(D64_BYTES_libheap), 0, 0, 0 },
    { D64_MEM_gpu,     "gpu",     { 0 }, gpu_bits,   WORDS(D64_BYTES_gpu),     0, 0, 0 },
    { D64_MEM_audio,   "audio",   { 0 }, audio_bits, WORDS(D64_BYTES_audio),   0, 0, 0 }
};

static unsigned routed;
static int scoped;
static int frozen;

static void allowed(owner_t *o, size_t bytes)
{
    if (frozen) {
        ++o->post;
        sys_error("pool %s alloc after boot bytes=%lu post_boot_allocations=%lu",
                  o->name, (unsigned long)bytes, (unsigned long)o->post);
    }
}

static void initialize(owner_t *o)
{
    if (o->initialized)
        return;
    sys_memory_boot();
    mem_library_claim(o->pool);
    mem_slots_init(&o->slots, o->pool, SLOT, o->bits, o->words);
    o->initialized = 1;
}

static owner_t *owner_of(const void *ptr)
{
    uintptr_t p = (uintptr_t)ptr;
    for (unsigned i = 0; i < sizeof(owners) / sizeof(owners[0]); ++i) {
        owner_t *o = &owners[i];
        uintptr_t b = (uintptr_t)o->slots.base;
        if (o->initialized && p >= b + sizeof(header_t) && p < b + mem_budget(o->pool))
            return o;
    }
    sys_error("library allocation pointer outside libheap/gpu/audio");
}

static header_t *header_of(owner_t *o, void *ptr)
{
    uintptr_t p = (uintptr_t)ptr;
    uintptr_t b = (uintptr_t)o->slots.base;
    header_t *h;
    if ((p & 15u) || p < b + sizeof(header_t) || p >= b + mem_budget(o->pool))
        sys_error("pool %s invalid free", o->name);
    h = (header_t *)(p - sizeof(header_t));
    if (h->magic != MAGIC || h->base != p - sizeof(header_t) || !h->slots ||
        h->slots > o->slots.count || h->base + h->slots * SLOT > b + mem_budget(o->pool) ||
        h->size > h->slots * SLOT - sizeof(header_t))
        sys_error("pool %s invalid allocation header", o->name);
    return h;
}

static void *allocate(owner_t *o, size_t align, size_t bytes)
{
    uint32_t n, budget;
    uint8_t *base;
    header_t *h;
    size_t payload = bytes ? bytes : 1u;

    allowed(o, bytes);
    initialize(o);
    if (align < 16u)
        align = 16u;
    budget = mem_budget(o->pool);
    if (align & (align - 1u))
        sys_error("pool %s invalid align %lu", o->name, (unsigned long)align);
    n = payload > budget ? 0u : (uint32_t)((payload + sizeof(header_t) + SLOT - 1u) / SLOT);
    if (!n || align > budget || n > o->slots.count - o->slots.used)
        sys_error("pool %s overflow: alloc %lu (align %lu), %lu/%lu used",
                  o->name, (unsigned long)bytes, (unsigned long)align,
                  (unsigned long)(o->slots.used * SLOT), (unsigned long)budget);
    base = (uint8_t *)mem_slots_take_offset(&o->slots, n, (uint32_t)align, sizeof(header_t));
    h = (header_t *)base;
    h->magic = MAGIC;
    h->base = (uint32_t)(uintptr_t)base;
    h->slots = n;
    h->size = (uint32_t)bytes;
    ++o->calls;
    return base + sizeof(header_t);
}

void *__wrap_memalign(size_t align, size_t bytes)
{
    void *p;
    disable_interrupts();
    p = allocate(&owners[routed], align, bytes);
    enable_interrupts();
    return p;
}

void *__wrap_malloc(size_t bytes)
{
    return __wrap_memalign(16u, bytes);
}

void *__wrap_calloc(size_t n, size_t bytes)
{
    void *p;
    owner_t *o = &owners[routed];
    disable_interrupts();
    allowed(o, bytes);
    if (bytes && n > mem_budget(o->pool) / bytes)
        sys_error("pool %s overflow calloc", o->name);
    p = allocate(o, 16u, n * bytes);
    memset(p, 0, n * bytes);
    enable_interrupts();
    return p;
}

void __wrap_free(void *p)
{
    owner_t *o;
    header_t *h;
    void *base;
    uint32_t n;
    disable_interrupts();
    o = p ? owner_of(p) : &owners[routed];
    if (frozen)
        sys_error("pool %s free after boot", o->name);
    if (!p) {
        enable_interrupts();
        return;
    }
    h = header_of(o, p);
    base = (void *)(uintptr_t)h->base;
    n = h->slots;
    h->magic = 0;
    mem_slots_release(&o->slots, base, n);
    enable_interrupts();
}

void *__wrap_realloc(void *p, size_t bytes)
{
    owner_t *o;
    header_t *h;
    void *next;
    uint32_t old, n;
    disable_interrupts();
    o = p ? owner_of(p) : &owners[routed];
    allowed(o, bytes);
    if (!p) {
        next = allocate(o, 16u, bytes);
        enable_interrupts();
        return next;
    }
    h = header_of(o, p);
    if (!bytes) {
        enable_interrupts();
        __wrap_free(p);
        return NULL;
    }
    old = h->size;
    next = allocate(o, 16u, bytes);
    memcpy(next, p, old < bytes ? old : bytes);
    n = h->slots;
    h->magic = 0;
    mem_slots_release(&o->slots, (void *)(uintptr_t)h->base, n);
    enable_interrupts();
    return next;
}

void *__wrap__malloc_r(struct _reent *r, size_t n) { (void)r; return __wrap_malloc(n); }
void *__wrap__calloc_r(struct _reent *r, size_t a, size_t b) { (void)r; return __wrap_calloc(a, b); }
void *__wrap__realloc_r(struct _reent *r, void *p, size_t n) { (void)r; return __wrap_realloc(p, n); }
void *__wrap__memalign_r(struct _reent *r, size_t a, size_t n) { (void)r; return __wrap_memalign(a, n); }
void __wrap__free_r(struct _reent *r, void *p) { (void)r; __wrap_free(p); }
void *__wrap_valloc(size_t n) { return __wrap_memalign(4096u, n); }
void *__wrap_pvalloc(size_t n) { return __wrap_memalign(4096u, n); }
void *__wrap__valloc_r(struct _reent *r, size_t n) { (void)r; return __wrap_valloc(n); }
void *__wrap__pvalloc_r(struct _reent *r, size_t n) { (void)r; return __wrap_pvalloc(n); }
void *__wrap_realloc_uncached(void *p, size_t n) { (void)p; (void)n; sys_error("realloc_uncached forbidden"); }
size_t __wrap_malloc_usable_size(void *p) { return p ? header_of(owner_of(p), p)->size : 0u; }
size_t __wrap__malloc_usable_size_r(struct _reent *r, void *p) { (void)r; return __wrap_malloc_usable_size(p); }
struct mallinfo __wrap_mallinfo(void) { struct mallinfo m; memset(&m, 0, sizeof(m)); return m; }
struct mallinfo __wrap__mallinfo_r(struct _reent *r) { (void)r; return __wrap_mallinfo(); }
void *__wrap_sbrk(ptrdiff_t n) { (void)n; sys_error("sbrk forbidden"); }
void *__wrap__sbrk_r(struct _reent *r, ptrdiff_t n) { (void)r; (void)n; sys_error("sbrk forbidden"); }
void *__wrap_sbrk_top(ptrdiff_t n) { (void)n; sys_error("sbrk_top forbidden"); }

void sys_heap_boot_pool_begin(int pool)
{
    if (frozen || scoped)
        sys_error("heap: invalid boot scope begin");
    for (unsigned i = 0; i < sizeof(owners) / sizeof(owners[0]); ++i) {
        if (owners[i].pool == pool) {
            routed = i;
            scoped = 1;
            return;
        }
    }
    sys_error("heap: unsupported boot pool %d", pool);
}

void sys_heap_boot_pool_end(void)
{
    if (!scoped)
        sys_error("heap: unmatched boot scope end");
    routed = 0;
    scoped = 0;
}

void *sys_heap_boot_alloc(int pool, size_t align, size_t bytes)
{
    for (unsigned i = 0; i < sizeof(owners) / sizeof(owners[0]); ++i) {
        if (owners[i].pool == pool) {
            void *p;
            disable_interrupts();
            p = allocate(&owners[i], align, bytes);
            enable_interrupts();
            return p;
        }
    }
    sys_error("heap: unsupported boot alloc pool %d", pool);
}

void sys_heap_freeze(void)
{
    if (scoped)
        sys_error("heap: freeze inside boot scope");
    frozen = 1;
}

void sys_heap_report(void)
{
    uint32_t post = 0;
    for (unsigned i = 0; i < sizeof(owners) / sizeof(owners[0]); ++i)
        post += owners[i].post;
    log_printf("heap: frozen=%d post_boot_allocations=%lu libheap_calls=%lu gpu_calls=%lu audio_calls=%lu\n",
               frozen, (unsigned long)post,
               (unsigned long)owners[0].calls,
               (unsigned long)owners[1].calls,
               (unsigned long)owners[2].calls);
}
