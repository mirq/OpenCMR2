/* Counters of the allocator in amiga_malloc.c (malloc, free, realloc and
 * calloc for both Amiga builds). Plain C types: both compiler domains may
 * include it. */
#ifndef OPENCMR2_AMIGA_MALLOC_H
#define OPENCMR2_AMIGA_MALLOC_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AmigaMallocStats {
    /* Since the last take. */
    unsigned long allocs;        /* blocks handed out (realloc moves included) */
    unsigned long frees;
    unsigned long systemAllocs;  /* calls to the OS allocator */
    unsigned long systemFrees;
    unsigned long mediumReused;  /* medium blocks served from their free list */
    unsigned long systemMicros;  /* time in the OS allocator; 0 on 68k */
    unsigned long systemRefused; /* OS allocations that failed */
    unsigned long largestRefused; /* the largest of them, in bytes */
    /* Now. */
    unsigned long retainedBytes; /* free medium blocks kept */
    unsigned long systemBytes;   /* held from the OS in total */
} AmigaMallocStats;

/* Fills stats and restarts the per-interval counters. */
void AmigaMalloc_TakeStats(AmigaMallocStats *stats);

#ifdef __cplusplus
}
#endif

#endif
