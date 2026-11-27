/*
 * malloc, free, realloc and calloc for the 68k and WarpOS builds, in place of
 * the C libraries'. Adapted from the author's civctp2 port.
 *
 * libnix keeps the heap as a list of exec MemHeaders and serves each call with
 * exec's first-fit Allocate(); free() walks the list to find the block's
 * header. newlib on WarpOS calls powerpc.library's AllocVecPPC and FreeVecPPC
 * for every block, with the same kind of walk: the 35-65 KB sound copies the
 * game makes whenever an engine sound restarts took 4-14 ms a pair in a stage.
 *
 * Here:
 * - up to 8 KB, size classes (fixed steps up to 256, then four per power of
 *   two), each with a free list: malloc and free are O(1). Blocks are carved
 *   from slabs of 64 KB (256 KB for the large classes) and go back to their
 *   class's list, never to the system, until the program ends;
 * - up to 1 MB, a system allocation of its own, rounded up to one of four
 *   sizes per power of two. A freed block is kept on its class's list while
 *   the kept blocks stay within MEDIUM_CAP, so a block of a size the game asks
 *   for again costs no system call;
 * - above 1 MB, a system allocation of its own, returned when freed.
 * The longword before every block names its kind and class. When the system
 * has no memory the kept medium blocks are returned to it first.
 *
 * WarpOS: blocks come from AllocVecPPC and keep the 32-byte alignment newlib's
 * malloc gave (a cache line of its own for every block). There is no lock: one
 * PowerPC task allocates. The 68k build takes Forbid() for the lists and the
 * exec calls.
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

#define ALIGN           AMIGA_MALLOC_ALIGN
#define SMALL_MAX       8192u
#define MEDIUM_MAX      (1024u * 1024u)
#define MEDIUM_CAP      (32u * 1024u * 1024u)
#define SLAB_BYTES      65536u
#define BIG_SLAB_BYTES  262144u
#define MAX_SMALL       48
#define MEDIUM_CLASSES  28          /* four for each power of two, 8 KB to 1 MB */

/* The longword before a block. */
#define TAG_MAGIC       0xA10C0000u
#define TAG_KIND        0x0000FF00u
#define TAG_SMALL       0x00000100u
#define TAG_MEDIUM      0x00000200u
#define TAG_LARGE       0x00000300u
#define TAG_CLASS       0x000000FFu

typedef struct Slab {
    struct Slab *next;
    size_t       bytes;
} Slab;

/* In front of a medium or large block, on the list of all of them. */
typedef struct Block {
    struct Block *next;
    struct Block *prev;
    size_t        bytes;          /* what the system gave */
} Block;

#define ROUND_UP(n)     (((n) + ALIGN - 1u) & ~(size_t)(ALIGN - 1u))
#define SMALL_HEADER    ALIGN
#define SLAB_HEADER     ROUND_UP(sizeof(Slab))
#define BLOCK_HEADER    ROUND_UP(sizeof(Block) + sizeof(uint32_t))

static size_t   s_smallSize[MAX_SMALL];          /* usable bytes */
static uint8_t  s_smallOf[SMALL_MAX / 16 + 1];   /* (size + 15) / 16 -> class */
static int      s_smallClasses;
static void    *s_smallFree[MAX_SMALL];          /* linked through their first word */
static uint8_t *s_bump[MAX_SMALL];               /* the rest of the current slab */
static uint8_t *s_bumpEnd[MAX_SMALL];
static Slab    *s_slabs;
static size_t   s_mediumSize[MEDIUM_CLASSES];
static void    *s_mediumFree[MEDIUM_CLASSES];
static Block   *s_blocks;
static size_t   s_retained;
static size_t   s_systemBytes;
static int      s_ready;
static int      s_closed;

static unsigned long s_allocs, s_frees, s_systemAllocs, s_systemFrees, s_mediumReused;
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

    for (size = SMALL_MAX, c = 0; size < MEDIUM_MAX; size <<= 1) {
        size_t const step = size / 4u;
        unsigned k;
        for (k = 1; k <= 4; ++k)
            s_mediumSize[c++] = size + step * k;
    }
    s_ready = 1;
}

static void set_tag(void *user, uint32_t tag)
{
    ((uint32_t *)user)[-1] = TAG_MAGIC | tag;
}

static void system_free(void *p, size_t bytes)
{
    uint32_t const t0 = TICKS();
    SYS_FREE(p, bytes);
    s_systemTicks += (uint32_t)(TICKS() - t0);
    s_systemFrees++;
    s_systemBytes -= bytes;
}

static void unlink_block(Block *b)
{
    if (b->prev)
        b->prev->next = b->next;
    else
        s_blocks = b->next;
    if (b->next)
        b->next->prev = b->prev;
}

/* Returns every kept medium block to the system. */
static void release_retained(void)
{
    int c;

    for (c = 0; c < MEDIUM_CLASSES; ++c) {
        while (s_mediumFree[c]) {
            uint8_t * const user = (uint8_t *)s_mediumFree[c];
            Block * const b = (Block *)(user - BLOCK_HEADER);
            s_mediumFree[c] = *(void **)user;
            s_retained -= b->bytes;
            unlink_block(b);
            system_free(b, b->bytes);
        }
    }
}

static void *system_alloc(size_t bytes)
{
    uint32_t t0 = TICKS();
    void *p = SYS_ALLOC(bytes);

    if (!p && s_retained) {
        release_retained();
        p = SYS_ALLOC(bytes);
    }
    s_systemTicks += (uint32_t)(TICKS() - t0);
    s_systemAllocs++;
    if (p)
        s_systemBytes += bytes;
    return p;
}

static void *small_alloc(int c)
{
    uint8_t *user = (uint8_t *)s_smallFree[c];

    if (user) {
        s_smallFree[c] = *(void **)user;
    } else {
        size_t const slot = s_smallSize[c] + SMALL_HEADER;
        if (!s_bump[c] || (size_t)(s_bumpEnd[c] - s_bump[c]) < slot) {
            size_t const bytes = slot <= 4096u ? SLAB_BYTES : BIG_SLAB_BYTES;
            Slab * const slab = (Slab *)system_alloc(bytes);
            if (!slab)
                return NULL;
            slab->next  = s_slabs;
            slab->bytes = bytes;
            s_slabs     = slab;
            s_bump[c]    = (uint8_t *)slab + SLAB_HEADER;
            s_bumpEnd[c] = (uint8_t *)slab + bytes;
        }
        user = s_bump[c] + SMALL_HEADER;
        s_bump[c] += slot;
    }

    set_tag(user, TAG_SMALL | (uint32_t)c);
    return user;
}

/* A block of its own: `size` usable bytes behind a Block. */
static void *block_alloc(size_t size, uint32_t tag)
{
    size_t const bytes = BLOCK_HEADER + size;
    Block *b;

    if (bytes < size)
        return NULL;                      /* wrapped */
    b = (Block *)system_alloc(bytes);
    if (!b)
        return NULL;
    b->bytes = bytes;
    b->prev  = NULL;
    b->next  = s_blocks;
    if (s_blocks)
        s_blocks->prev = b;
    s_blocks = b;
    set_tag((uint8_t *)b + BLOCK_HEADER, tag);
    return (uint8_t *)b + BLOCK_HEADER;
}

static void *medium_alloc(size_t size)
{
    int c = 0;
    uint8_t *user;

    while (s_mediumSize[c] < size)
        ++c;
    user = (uint8_t *)s_mediumFree[c];
    if (user) {
        s_mediumFree[c] = *(void **)user;
        s_retained -= ((Block *)(user - BLOCK_HEADER))->bytes;
        s_mediumReused++;
        return user;
    }
    return block_alloc(s_mediumSize[c], TAG_MEDIUM | (uint32_t)c);
}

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
    else if (size <= MEDIUM_MAX)
        p = medium_alloc(size);
    else
        p = block_alloc(size, TAG_LARGE);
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
    case TAG_MEDIUM:
        return c < MEDIUM_CLASSES ? s_mediumSize[c] : 0;
    case TAG_LARGE:
        return ((const Block *)((const uint8_t *)ptr - BLOCK_HEADER))->bytes - BLOCK_HEADER;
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
            Block * const b = (Block *)((uint8_t *)ptr - BLOCK_HEADER);
            if ((tag & TAG_KIND) == TAG_MEDIUM && s_retained + b->bytes <= MEDIUM_CAP) {
                *(void **)ptr = s_mediumFree[tag & TAG_CLASS];
                s_mediumFree[tag & TAG_CLASS] = ptr;
                s_retained += b->bytes;
            } else {
                unlink_block(b);
                system_free(b, b->bytes);
            }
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
    stats->mediumReused = s_mediumReused;
#if defined(OPENCMR2_WARPOS)
    {
        uint32_t const rate = WosClock_Rate();
        stats->systemMicros = rate ? (unsigned long)(s_systemTicks * 1000000u / rate) : 0;
    }
#else
    stats->systemMicros = 0;
#endif
    stats->retainedBytes = (unsigned long)s_retained;
    stats->systemBytes = (unsigned long)s_systemBytes;
    s_allocs = s_frees = s_systemAllocs = s_systemFrees = s_mediumReused = 0;
    s_systemTicks = 0;
    UNLOCK();
}

/* Gives every block back to the system. */
void amiga_malloc_exit(void);
void amiga_malloc_exit(void)
{
    int c;

    LOCK();
    s_closed = 1;
    while (s_blocks) {
        Block * const b = s_blocks;
        s_blocks = b->next;
        system_free(b, b->bytes);
    }
    while (s_slabs) {
        Slab * const s = s_slabs;
        s_slabs = s->next;
        system_free(s, s->bytes);
    }
    for (c = 0; c < MAX_SMALL; ++c) {
        s_smallFree[c] = NULL;
        s_bump[c] = NULL;
        s_bumpEnd[c] = NULL;
    }
    for (c = 0; c < MEDIUM_CLASSES; ++c)
        s_mediumFree[c] = NULL;
    s_retained = 0;
    UNLOCK();
}

#if defined(AMIGA_MALLOC_HOST_TEST)
/* The host test calls amiga_malloc_exit itself. */
void am_host_reopen(void);
void am_host_reopen(void)
{
    s_closed = 0;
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
