/*
 * malloc, free, realloc and calloc for the 68k and WarpOS builds, in place of
 * the C libraries'. Adapted from the author's civctp2 port.
 *
 * libnix keeps the heap as a list of exec MemHeaders and serves each call with
 * exec's first-fit Allocate(); free() walks the list to find the block's
 * header. newlib on WarpOS calls powerpc.library's AllocVecPPC and FreeVecPPC
 * for every block. Both are slow on the game's heap (the 35-65 KB sound copies
 * an engine sound makes on every restart took 4-14 ms a pair in a stage), and
 * on WarpOS AllocVecPPC also coordinates with the 68k side: on the reference
 * A4000 it sometimes never returned (the game task slept on SIGF_SINGLE with
 * 22 MB of PPC memory free), freezing the game at random, most often while a
 * stage loaded.
 *
 * So the system is asked for memory in chunks of CHUNK_BYTES, and most
 * requests are served from them:
 * - up to 8 KB, size classes (fixed steps up to 256, then four per power of
 *   two), each with a free list: malloc and free are O(1). Blocks are carved
 *   from slabs of 64 KB (256 KB for the large classes), and go back to their
 *   class's list, never to the chunks;
 * - up to OWN_MAX, and the slabs themselves, a boundary-tag allocator inside
 *   the chunks: free blocks merge with free neighbours and sit in bins of four
 *   per power of two, found through a bitmap;
 * - above OWN_MAX, a system block of its own each, as newlib did.
 * Memory goes back as soon as it can: a block of its own when it is freed, a
 * chunk when it is wholly free, unless it is the only free chunk-sized space
 * left. The PPC memory of the WarpOS build is shared with MiniGL, and a heap
 * that kept what a stage freed starved it: on the reference A4000 the screen
 * stopped updating in the next stage while the game ran on.
 * The longword before every block names its kind (and class).
 *
 * WarpOS: blocks keep the 32-byte alignment newlib's malloc gave (a cache line
 * of their own). There is no lock: one PowerPC task allocates. The 68k build
 * takes Forbid() for the lists and the exec calls.
 *
 * All memory goes back to the system when the program ends: AmigaOS does not
 * take a program's memory back by itself. A free() after that is ignored.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/amiga/amiga_malloc.h"

#if defined(AMIGA_MALLOC_HOST_TEST)
/* The host test supplies the system calls and keeps its own C library. */
#define malloc   am_malloc
#define free     am_free
#define realloc  am_realloc
#define calloc   am_calloc
void *am_host_sys_alloc(size_t bytes);
void  am_host_sys_free(void *p, size_t bytes);
#ifndef AMIGA_MALLOC_ALIGN
#define AMIGA_MALLOC_ALIGN 8u
#endif
#define LOCK()          ((void)0)
#define UNLOCK()        ((void)0)
#define SYS_ALLOC(n)    am_host_sys_alloc(n)
#define SYS_FREE(p, n)  am_host_sys_free((p), (n))
#define TICKS()         0u

#elif defined(OPENCMR2_WARPOS)
#include "platform/warpos/wos_clock.h"
#include "platform/amiga/amiga_os_begin.h"
#include <exec/types.h>
#include <exec/memory.h>
#include <powerpc/powerpc.h>
#include <powerpc/powerpc_protos.h>
#include "platform/amiga/amiga_os_end.h"
#define AMIGA_MALLOC_ALIGN 32u
#define LOCK()          ((void)0)
#define UNLOCK()        ((void)0)
#define SYS_ALLOC(n)    AllocVecPPC((n), MEMF_ANY, 32)
#define SYS_FREE(p, n)  ((void)(n), FreeVecPPC(p))
static inline uint32_t time_base(void)
{
    uint32_t t;
    __asm__ volatile("mftb %0" : "=r"(t));
    return t;
}
#define TICKS()         time_base()

#else
#include <stabs.h>
#include <exec/types.h>
#include <exec/memory.h>
#include <proto/exec.h>
#define AMIGA_MALLOC_ALIGN 8u
#define LOCK()          Forbid()
#define UNLOCK()        Permit()
#define SYS_ALLOC(n)    AllocMem((n), MEMF_ANY)
#define SYS_FREE(p, n)  FreeMem((p), (n))
#define TICKS()         0u
#endif

#ifndef AMIGA_MALLOC_CHUNK
#define AMIGA_MALLOC_CHUNK (2u * 1024u * 1024u)
#endif

#define ALIGN           AMIGA_MALLOC_ALIGN
#define CHUNK_BYTES     ((size_t)AMIGA_MALLOC_CHUNK)
#define OWN_MAX         (CHUNK_BYTES / 4u)  /* larger requests get a block of their own */
#define SMALL_MAX       8192u
#define SLAB_BYTES      65536u
#define BIG_SLAB_BYTES  262144u
#define MAX_SMALL       48
#define BINS            96
#define SPLIT_MIN       512u        /* smallest free block worth splitting off */

/* The longword before a block. */
#define TAG_MAGIC       0xA10C0000u
#define TAG_KIND        0x0000FF00u
#define TAG_SMALL       0x00000100u
#define TAG_REGION      0x00000200u
#define TAG_CLASS       0x000000FFu

#define ROUND_UP(n)     (((n) + ALIGN - 1u) & ~(size_t)(ALIGN - 1u))

/* A block of the chunk allocator. `size` covers the header and is a multiple
 * of ALIGN; its low bit marks a free block. The links are used while free.
 * The tag longword (in use) is the last one of the header. */
typedef struct Region {
    size_t         size;
    size_t         prevSize;    /* size of the block before it; 0 for the first */
    struct Region *next;
    struct Region *prev;
} Region;

typedef struct Chunk {
    struct Chunk *next;
    size_t        bytes;        /* what the system gave */
} Chunk;

#define REGION_HEADER   ROUND_UP(sizeof(Region) + sizeof(uint32_t))
#define CHUNK_HEADER    ROUND_UP(sizeof(Chunk))
#define FREE_BIT        ((size_t)1)
#define SIZE_OF(r)      ((r)->size & ~FREE_BIT)
#define IS_FREE(r)      (((r)->size & FREE_BIT) != 0)
#define USER_OF(r)      ((uint8_t *)(r) + REGION_HEADER)
#define REGION_OF(p)    ((Region *)((uint8_t *)(p) - REGION_HEADER))
#define NEXT_OF(r)      ((Region *)((uint8_t *)(r) + SIZE_OF(r)))

static size_t   s_smallSize[MAX_SMALL];          /* usable bytes */
static uint8_t  s_smallOf[SMALL_MAX / 16 + 1];   /* (size + 15) / 16 -> class */
static int      s_smallClasses;
static void    *s_smallFree[MAX_SMALL];          /* linked through their first word */
static uint8_t *s_bump[MAX_SMALL];               /* the rest of the current slab */
static uint8_t *s_bumpEnd[MAX_SMALL];
static Region  *s_bin[BINS];
static uint32_t s_binMap[(BINS + 31) / 32];
static Chunk   *s_chunks;
static size_t   s_freeBytes;                     /* in free regions */
static size_t   s_systemBytes;
static int      s_ready;
static int      s_closed;

static unsigned long s_allocs, s_frees, s_systemAllocs, s_systemFrees, s_regionReused;
static unsigned long s_systemRefused, s_largestRefused;
static uint64_t s_systemTicks;

static void init_classes(void)
{
    size_t size;
    size_t i;
    int c = 0;

    /* Every class is a multiple of ALIGN, so every block stays aligned. */
    for (size = ALIGN > 16u ? ALIGN : 16u; size <= 256u; size += ALIGN > 16u ? ALIGN : 16u)
        s_smallSize[c++] = size;
    for (size = 256u; size < SMALL_MAX; size <<= 1) {
        size_t const step = size / 4u;
        unsigned k;
        for (k = 1; k <= 4; ++k)
            s_smallSize[c++] = size + step * k;
    }
    s_smallClasses = c;

    for (i = 0, c = 0; i <= SMALL_MAX / 16u; ++i) {
        while (s_smallSize[c] < i * 16u)
            ++c;
        s_smallOf[i] = (uint8_t)c;
    }
    s_ready = 1;
}

static void set_tag(void *user, uint32_t tag)
{
    ((uint32_t *)user)[-1] = TAG_MAGIC | tag;
}

/* ---- The system ---------------------------------------------------------- */

static void *system_alloc(size_t bytes)
{
    uint32_t const t0 = TICKS();
    void * const p = SYS_ALLOC(bytes);

    s_systemTicks += (uint32_t)(TICKS() - t0);
    s_systemAllocs++;
    if (p) {
        s_systemBytes += bytes;
    } else {
        s_systemRefused++;
        if (bytes > s_largestRefused)
            s_largestRefused = (unsigned long)bytes;
    }
    return p;
}

static void system_free(void *p, size_t bytes)
{
    uint32_t const t0 = TICKS();
    SYS_FREE(p, bytes);
    s_systemTicks += (uint32_t)(TICKS() - t0);
    s_systemFrees++;
    s_systemBytes -= bytes;
}

/* ---- The chunk allocator ------------------------------------------------- */

/* Bins: below 256 bytes one, then four for each power of two. */
static int bin_of(size_t size)
{
    int e = 0;
    size_t s = size;
    int b;

    if (size < 256u)
        return 0;
    while (s >>= 1)
        ++e;
    b = (e - 8) * 4 + (int)((size >> (e - 2)) & 3u) + 1;
    return b < BINS ? b : BINS - 1;
}

static void bin_insert(Region *r)
{
    int const b = bin_of(SIZE_OF(r));

    r->size |= FREE_BIT;
    r->prev = NULL;
    r->next = s_bin[b];
    if (s_bin[b])
        s_bin[b]->prev = r;
    s_bin[b] = r;
    s_binMap[b >> 5] |= 1u << (b & 31);
    s_freeBytes += SIZE_OF(r);
}

static void bin_remove(Region *r)
{
    int const b = bin_of(SIZE_OF(r));

    if (r->prev)
        r->prev->next = r->next;
    else
        s_bin[b] = r->next;
    if (r->next)
        r->next->prev = r->prev;
    if (!s_bin[b])
        s_binMap[b >> 5] &= ~(1u << (b & 31));
    r->size &= ~FREE_BIT;
    s_freeBytes -= SIZE_OF(r);
}

/* A free block of at least `size` bytes, taken out of its bin, or NULL. */
static Region *bin_take(size_t size)
{
    int b = bin_of(size);
    Region *r;

    /* Its own bin holds blocks smaller than `size` too: first fit there. */
    for (r = s_bin[b]; r; r = r->next) {
        if (SIZE_OF(r) >= size) {
            bin_remove(r);
            return r;
        }
    }
    /* Any block of a higher bin fits. */
    for (++b; b < BINS; ++b) {
        uint32_t const word = s_binMap[b >> 5] >> (b & 31);
        if (word == 0) {
            b |= 31;                    /* the rest of this word is empty */
            continue;
        }
        if (word & 1u) {
            r = s_bin[b];
            bin_remove(r);
            return r;
        }
    }
    return NULL;
}

/* A new chunk with room for a block of `need` bytes: its one free block, not
 * in a bin. A request above OWN_MAX gets a chunk of just its size. */
static Region *add_chunk(size_t need)
{
    size_t bytes = CHUNK_BYTES;
    Chunk *c;
    Region *first;
    Region *end;

    if (need > OWN_MAX) {
        bytes = CHUNK_HEADER + need + REGION_HEADER + ALIGN;
        if (bytes < need)
            return NULL;                /* wrapped */
    }
    c = (Chunk *)system_alloc(bytes);
    if (!c)
        return NULL;
    c->bytes = bytes;
    c->next = s_chunks;
    s_chunks = c;

    /* One free block, then an in-use block of size 0 that ends the chunk. */
    first = (Region *)((uint8_t *)c + CHUNK_HEADER);
    first->size = (bytes - CHUNK_HEADER - REGION_HEADER) & ~(size_t)(ALIGN - 1u);
    first->prevSize = 0;
    end = NEXT_OF(first);
    end->size = 0;
    end->prevSize = first->size;
    return first;
}

static void *region_alloc(size_t usable)
{
    size_t const rounded = ROUND_UP(usable);
    size_t need = rounded + REGION_HEADER;
    Region *r;
    size_t rest;

    if (rounded < usable || need < rounded)
        return NULL;                    /* wrapped */
    if (need < SPLIT_MIN)
        need = SPLIT_MIN;
    r = need <= OWN_MAX ? bin_take(need) : NULL;
    if (r) {
        s_regionReused++;
    } else {
        r = add_chunk(need);
        if (!r)
            return NULL;
    }

    rest = SIZE_OF(r) - need;
    if (rest >= SPLIT_MIN) {
        Region * const tail = (Region *)((uint8_t *)r + need);
        tail->size = rest;
        tail->prevSize = need;
        NEXT_OF(tail)->prevSize = rest;
        r->size = need;
        bin_insert(tail);
    }
    set_tag(USER_OF(r), TAG_REGION);
    return USER_OF(r);
}

/* The chunk whose first block is `first`. */
static Chunk *chunk_of(const Region *first)
{
    Chunk *c;
    for (c = s_chunks; c; c = c->next) {
        if ((const uint8_t *)c + CHUNK_HEADER == (const uint8_t *)first)
            return c;
    }
    return NULL;
}

static void region_free(void *user)
{
    Region *r = REGION_OF(user);
    Region * const next = NEXT_OF(r);

    if (IS_FREE(next)) {                /* merge with the block after */
        bin_remove(next);
        r->size += next->size;
        NEXT_OF(r)->prevSize = r->size;
    }
    if (r->prevSize != 0) {             /* and with the block before */
        Region * const prev = (Region *)((uint8_t *)r - r->prevSize);
        if (IS_FREE(prev)) {
            bin_remove(prev);
            prev->size += r->size;
            NEXT_OF(prev)->prevSize = prev->size;
            r = prev;
        }
    }

    /* A wholly free chunk goes back, but one free chunk's worth is kept so
     * that alternating malloc/free does not call the system each time. */
    if (r->prevSize == 0 && NEXT_OF(r)->size == 0) {
        Chunk * const c = chunk_of(r);
        if (c && (c->bytes != CHUNK_BYTES || s_freeBytes >= CHUNK_BYTES - CHUNK_HEADER - REGION_HEADER)) {
            Chunk **link = &s_chunks;
            while (*link != c)
                link = &(*link)->next;
            *link = c->next;
            system_free(c, c->bytes);
            return;
        }
    }
    bin_insert(r);
}

/* ---- Small blocks ------------------------------------------------------- */

static void *small_alloc(int c)
{
    uint8_t *user = (uint8_t *)s_smallFree[c];

    if (user) {
        s_smallFree[c] = *(void **)user;
    } else {
        size_t const slot = s_smallSize[c] + ALIGN;
        if (!s_bump[c] || (size_t)(s_bumpEnd[c] - s_bump[c]) < slot) {
            size_t const bytes = slot <= 4096u ? SLAB_BYTES : BIG_SLAB_BYTES;
            uint8_t * const slab = (uint8_t *)region_alloc(bytes);
            if (!slab)
                return NULL;
            s_bump[c]    = slab;
            s_bumpEnd[c] = slab + bytes;
        }
        user = s_bump[c] + ALIGN;
        s_bump[c] += slot;
    }

    set_tag(user, TAG_SMALL | (uint32_t)c);
    return user;
}

/* ---- Entry points ------------------------------------------------------- */

/* The allocation itself, under a name the compiler does not take for malloc:
 * calloc's malloc + memset could otherwise be turned back into a call to
 * calloc, itself. */
static void *allocate(size_t size)
{
    void *p;

    LOCK();
    if (!s_ready)
        init_classes();
    if (size <= SMALL_MAX)
        p = small_alloc(s_smallOf[(size + 15u) >> 4]);
    else
        p = region_alloc(size);
    if (p)
        s_allocs++;
    UNLOCK();
    return p;
}

/* Usable bytes of a block of ours, 0 for anything else. */
static size_t usable(const void *ptr)
{
    uint32_t const tag = ((const uint32_t *)ptr)[-1];
    uint32_t const c = tag & TAG_CLASS;

    if ((tag & 0xFFFF0000u) != TAG_MAGIC)
        return 0;
    switch (tag & TAG_KIND) {
    case TAG_SMALL:
        return c < (uint32_t)s_smallClasses ? s_smallSize[c] : 0;
    case TAG_REGION: {
        const Region * const r = REGION_OF(ptr);
        return IS_FREE(r) ? 0 : SIZE_OF(r) - REGION_HEADER;
    }
    default:
        return 0;
    }
}

void *malloc(size_t size)
{
    return allocate(size);
}

void free(void *ptr)
{
    uint32_t tag;

    if (!ptr || s_closed)
        return;

    LOCK();
    if (usable(ptr) != 0) {               /* else not ours: left alone */
        tag = ((uint32_t *)ptr)[-1];
        s_frees++;
        if ((tag & TAG_KIND) == TAG_SMALL) {
            *(void **)ptr = s_smallFree[tag & TAG_CLASS];
            s_smallFree[tag & TAG_CLASS] = ptr;
        } else {
            region_free(ptr);
        }
    }
    UNLOCK();
}

void *realloc(void *ptr, size_t size)
{
    size_t old;
    void *p;

    if (!ptr || s_closed)
        return allocate(size);
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    old = usable(ptr);
    if (old == 0)
        return NULL;
    if (size <= old)
        return ptr;
    p = allocate(size);
    if (!p)
        return NULL;
    memcpy(p, ptr, old);
    free(ptr);
    return p;
}

void *calloc(size_t count, size_t size)
{
    size_t const bytes = count * size;
    void *p;

    if (size && bytes / size != count)
        return NULL;
    p = allocate(bytes);
    if (p)
        memset(p, 0, bytes);
    return p;
}

void AmigaMalloc_TakeStats(AmigaMallocStats *stats)
{
    LOCK();
    stats->allocs = s_allocs;
    stats->frees = s_frees;
    stats->systemAllocs = s_systemAllocs;
    stats->systemFrees = s_systemFrees;
    stats->mediumReused = s_regionReused;
    stats->systemRefused = s_systemRefused;
    stats->largestRefused = s_largestRefused;
#if defined(OPENCMR2_WARPOS)
    {
        uint32_t const rate = WosClock_Rate();
        stats->systemMicros = rate ? (unsigned long)(s_systemTicks * 1000000u / rate) : 0;
    }
#else
    stats->systemMicros = 0;
#endif
    stats->retainedBytes = (unsigned long)s_freeBytes;
    stats->systemBytes = (unsigned long)s_systemBytes;
    s_allocs = s_frees = s_systemAllocs = s_systemFrees = s_regionReused = 0;
    s_systemRefused = s_largestRefused = 0;
    s_systemTicks = 0;
    UNLOCK();
}

/* Gives every chunk back to the system. */
void amiga_malloc_exit(void);
void amiga_malloc_exit(void)
{
    int c;

    LOCK();
    s_closed = 1;
    while (s_chunks) {
        Chunk * const k = s_chunks;
        s_chunks = k->next;
        system_free(k, k->bytes);
    }
    for (c = 0; c < MAX_SMALL; ++c) {
        s_smallFree[c] = NULL;
        s_bump[c] = NULL;
        s_bumpEnd[c] = NULL;
    }
    for (c = 0; c < BINS; ++c)
        s_bin[c] = NULL;
    memset(s_binMap, 0, sizeof(s_binMap));
    s_freeBytes = 0;
    UNLOCK();
}

#if defined(AMIGA_MALLOC_HOST_TEST)
/* The host test calls amiga_malloc_exit itself. */
void am_host_reopen(void);
void am_host_reopen(void)
{
    s_closed = 0;
}

/* Walks every chunk: the blocks tile it, sizes and prevSize agree, no two
 * free blocks touch, the bins hold exactly the free blocks, and the free
 * bytes add up. Returns 0 when consistent. */
int am_host_check(void);
int am_host_check(void)
{
    size_t freeBytes = 0, freeBlocks = 0, binned = 0;
    Chunk *c;
    int b;

    for (c = s_chunks; c; c = c->next) {
        Region *r = (Region *)((uint8_t *)c + CHUNK_HEADER);
        size_t prevSize = 0;
        int prevFree = 0;
        for (;;) {
            if (r->prevSize != prevSize)
                return 1;
            if (SIZE_OF(r) == 0)
                break;
            if (SIZE_OF(r) % ALIGN != 0)
                return 2;
            if (IS_FREE(r)) {
                if (prevFree)
                    return 3;
                freeBytes += SIZE_OF(r);
                freeBlocks++;
            }
            prevFree = IS_FREE(r);
            prevSize = SIZE_OF(r);
            r = NEXT_OF(r);
            if ((uint8_t *)r + REGION_HEADER > (uint8_t *)c + c->bytes)
                return 4;
        }
    }
    for (b = 0; b < BINS; ++b) {
        const Region *r;
        int const mapped = (s_binMap[b >> 5] >> (b & 31)) & 1;
        if (mapped != (s_bin[b] != NULL))
            return 6;
        for (r = s_bin[b]; r; r = r->next) {
            if (!IS_FREE(r) || bin_of(SIZE_OF(r)) != b)
                return 7;
            binned++;
        }
    }
    if (binned != freeBlocks)
        return 8;
    return freeBytes == s_freeBytes ? 0 : 5;
}

#elif defined(OPENCMR2_WARPOS)

/* newlib's other entry points (its mallocglue.o, which would bring back the
 * AllocVecPPC malloc, must not be linked). */
struct _reent;

void *_malloc_r(struct _reent *r, size_t size)             { (void)r; return allocate(size); }
void  _free_r(struct _reent *r, void *ptr)                  { (void)r; free(ptr); }
void *_realloc_r(struct _reent *r, void *ptr, size_t size)  { (void)r; return realloc(ptr, size); }
void *_calloc_r(struct _reent *r, size_t n, size_t size)    { (void)r; return calloc(n, size); }

/* Every block has a cache line's alignment; nothing here asks for more. */
void *memalign(size_t align, size_t size)
{
    return align <= ALIGN ? allocate(size) : NULL;
}

void *_memalign_r(struct _reent *r, size_t align, size_t size)
{
    (void)r;
    return memalign(align, size);
}

/* startupwos.o's _exit runs the static destructors (.dtors) and then the exit
 * list in .fini, entries of {function, priority}, highest priority first:
 * doexit (210: atexit handlers and stdio), the runtime's file and library
 * closes (down to 120). The heap goes after all of them. */
__asm__(".section .fini,\"a\"\n"
        "\t.long amiga_malloc_exit\n"
        "\t.long 1\n"
        "\t.previous\n");

#else

/* Where libnix's own malloc freed its memory: after the program's destructors
 * and libnix's other clean-up. */
ADD2EXIT(amiga_malloc_exit, -50);

#endif
