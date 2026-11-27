// The allocator of the Amiga builds (src/platform/amiga/amiga_malloc.c),
// compiled with AMIGA_MALLOC_HOST_TEST: its entry points are am_malloc & co.
// and the system calls are the two functions below.
#include "platform/amiga/amiga_malloc.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#ifndef AMIGA_MALLOC_ALIGN
#define AMIGA_MALLOC_ALIGN 8u
#endif

extern "C" {
void *am_malloc(size_t);
void am_free(void *);
void *am_realloc(void *, size_t);
void *am_calloc(size_t, size_t);
void amiga_malloc_exit(void);
void am_host_reopen(void);
int am_host_check(void);
}

namespace {

const size_t kChunk = 2u * 1024u * 1024u;   // the allocator's default chunk
const size_t kOwnMax = kChunk / 4u;         // larger requests get a system block each

int failures;
std::map<void *, size_t> s_system;  // live system blocks and their sizes
size_t s_systemLimit = SIZE_MAX;    // bytes the "system" has in total

void Check(bool condition, const char *what)
{
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

size_t SystemBytes()
{
    size_t total = 0;
    for (const auto &block : s_system)
        total += block.second;
    return total;
}

} // namespace

extern "C" void *am_host_sys_alloc(size_t bytes)
{
    if (bytes > s_systemLimit || SystemBytes() > s_systemLimit - bytes)
        return NULL;
    void *p = NULL;
    if (posix_memalign(&p, 32, bytes) != 0)
        return NULL;
    std::memset(p, 0xAA, bytes);    // AmigaOS memory is not zeroed
    s_system[p] = bytes;
    return p;
}

extern "C" void am_host_sys_free(void *p, size_t bytes)
{
    auto it = s_system.find(p);
    Check(it != s_system.end(), "freed block came from the system");
    if (it == s_system.end())
        return;
    Check(it->second == bytes, "freed with the size it was allocated with");
    s_system.erase(it);
    std::free(p);
}

namespace {

AmigaMallocStats Stats()
{
    AmigaMallocStats stats;
    AmigaMalloc_TakeStats(&stats);
    return stats;
}

bool Aligned(const void *p)
{
    return ((uintptr_t)p % AMIGA_MALLOC_ALIGN) == 0;
}

void Fill(void *p, size_t size, unsigned seed)
{
    unsigned char *b = static_cast<unsigned char *>(p);
    for (size_t i = 0; i < size; i++)
        b[i] = (unsigned char)(seed + i * 7);
}

bool Holds(const void *p, size_t size, unsigned seed)
{
    const unsigned char *b = static_cast<const unsigned char *>(p);
    for (size_t i = 0; i < size; i++)
        if (b[i] != (unsigned char)(seed + i * 7))
            return false;
    return true;
}

void Consistent(const char *where)
{
    int const result = am_host_check();
    if (result != 0)
        std::printf("FAIL: heap inconsistent (%d) %s\n", result, where);
    Check(result == 0, "heap consistent");
}

const size_t kBoundaries[] = { 0, 1, 15, 16, 17, 31, 32, 33, 255, 256, 257, 320, 321, 4096, 4097, 8191, 8192,
                               8193, 10240, 10241, 35628, 44888, 65974, 524288, 1048575, 1048576, 1048577,
                               3000000, 7000000, 9000000 };

void EveryBoundary()
{
    std::vector<void *> blocks;
    unsigned seed = 1;
    for (size_t size : kBoundaries) {
        void *p = am_malloc(size);
        Check(p != NULL, "allocation succeeds");
        Check(Aligned(p), "block is aligned");
        Fill(p, size, seed++);
        blocks.push_back(p);
    }
    seed = 1;
    for (size_t i = 0; i < blocks.size(); i++)
        Check(Holds(blocks[i], kBoundaries[i], seed++), "blocks do not overlap");
    Consistent("after the boundaries");
    for (void *p : blocks)
        am_free(p);
    Consistent("after freeing the boundaries");
}

void ManyBlocksDoNotOverlap()
{
    std::vector<std::pair<void *, size_t> > live;
    unsigned long state = 7;
    for (int i = 0; i < 40000; i++) {
        state = state * 1103515245u + 12345u;
        if (!live.empty() && (state >> 8) % 3 == 0) {
            size_t k = (state >> 16) % live.size();
            Check(Holds(live[k].first, live[k].second, (unsigned)live[k].second), "contents survive");
            am_free(live[k].first);
            live[k] = live.back();
            live.pop_back();
        } else {
            unsigned const pick = (unsigned)(state & 31);
            size_t size = (state >> 16) % (pick == 0 ? 3000000 : pick < 8 ? 90000 : 700);
            void *p = am_malloc(size);
            Check(p != NULL && Aligned(p), "churn allocation");
            Fill(p, size, (unsigned)size);
            live.push_back(std::make_pair(p, size));
        }
        if (i % 4000 == 0)
            Consistent("during the churn");
    }
    for (auto &b : live) {
        Check(Holds(b.first, b.second, (unsigned)b.second), "contents survive to the end");
        am_free(b.first);
    }
    Consistent("after the churn");
}

void ReuseNeedsNoSystemCall()
{
    void *small = am_malloc(100);
    void *medium = am_malloc(44888);
    am_free(small);
    am_free(medium);
    Stats();
    Check(am_malloc(100) == small, "a small block comes back");
    void *again = am_malloc(44888);
    AmigaMallocStats stats = Stats();
    Check(stats.systemAllocs == 0 && stats.systemFrees == 0, "reuse makes no system call");
    Check(stats.allocs == 2, "allocations are counted");
    am_free(small);
    am_free(again);
}

void FreedNeighboursMerge()
{
    // Fill most of a fresh chunk with neighbours, free them all: the chunk
    // must be one free block again (kept: it is the only free space), big
    // enough for the largest chunk allocation without a system call.
    amiga_malloc_exit();
    am_host_reopen();
    std::vector<void *> blocks;
    for (int i = 0; i < 18; i++)
        blocks.push_back(am_malloc(100000));
    for (size_t i = 0; i < blocks.size(); i += 2)
        am_free(blocks[i]);
    for (size_t i = 1; i < blocks.size(); i += 2)
        am_free(blocks[i]);
    Consistent("after freeing neighbours");
    Stats();
    void *big = am_malloc(kOwnMax - 64);
    AmigaMallocStats stats = Stats();
    Check(big != NULL, "a chunk-sized block fits after the merge");
    Check(stats.systemAllocs == 0, "the merged chunk serves it without a system call");
    am_free(big);
    Consistent("after the big block");
}

void OversizedChunkGoesBack()
{
    Stats();
    void *p = am_malloc(kChunk + 4u * 1024u * 1024u);
    Check(p != NULL, "an oversized block is served");
    am_free(p);
    AmigaMallocStats stats = Stats();
    Check(stats.systemAllocs == 1 && stats.systemFrees == 1, "an oversized chunk goes back when free");
    Consistent("after the oversized block");
}

void MemoryGoesBack()
{
    // A stage's worth of chunks freed: all but one chunk go back, and a block
    // of its own goes back at once.
    amiga_malloc_exit();
    am_host_reopen();
    std::vector<void *> blocks;
    for (int i = 0; i < 100; i++)
        blocks.push_back(am_malloc(100000));
    Check(SystemBytes() >= 4 * kChunk, "the blocks fill several chunks");
    for (void *p : blocks)
        am_free(p);
    Consistent("after freeing the stage");
    Check(SystemBytes() == kChunk, "one free chunk is kept, the others go back");

    Stats();
    void *own = am_malloc(kOwnMax + 1);
    Check(SystemBytes() > kChunk + kOwnMax, "a block above the limit has its own system block");
    am_free(own);
    AmigaMallocStats stats = Stats();
    Check(stats.systemAllocs == 1 && stats.systemFrees == 1, "and it goes back when freed");
    Check(SystemBytes() == kChunk, "nothing else is held");
    Consistent("after the own block");
}

void ChunksAreFew()
{
    // A stage load's worth of allocations makes a handful of system calls.
    amiga_malloc_exit();
    am_host_reopen();
    Stats();
    std::vector<void *> blocks;
    unsigned long state = 99;
    for (int i = 0; i < 13000; i++) {
        state = state * 1103515245u + 12345u;
        blocks.push_back(am_malloc((state >> 16) % ((state & 7) == 0 ? 120000 : 2000)));
    }
    AmigaMallocStats stats = Stats();
    std::printf("amiga_malloc: 13000 allocations, %lu system calls, %lu KB held\n", stats.systemAllocs,
                stats.systemBytes / 1024u);
    Check(stats.systemAllocs <= stats.systemBytes / kChunk + 1, "only chunks come from the system");
    for (void *p : blocks)
        am_free(p);
    Consistent("after the stage load");
}

void FailureIsReported()
{
    amiga_malloc_exit();
    am_host_reopen();
    s_systemLimit = 0;
    Check(am_malloc(100) == NULL, "no memory returns NULL (small)");
    Check(am_malloc(100000) == NULL, "no memory returns NULL (region)");
    AmigaMallocStats stats = Stats();
    Check(stats.systemRefused >= 2, "refusals are counted");
    s_systemLimit = SIZE_MAX;
    void *p = am_malloc(100000);
    Check(p != NULL, "allocation works again once memory is back");
    am_free(p);
    Consistent("after the refusals");
}

void CallocZeroesAndChecksOverflow()
{
    for (size_t size : { (size_t)24, (size_t)20000, (size_t)2000000 }) {
        void *dirty = am_malloc(size);
        std::memset(dirty, 0x5A, size);
        am_free(dirty);
        unsigned char *p = static_cast<unsigned char *>(am_calloc(1, size));
        bool zero = p != NULL;
        for (size_t i = 0; zero && i < size; i++)
            zero = p[i] == 0;
        Check(zero, "calloc zeroes reused memory too");
        am_free(p);
    }
    Check(am_calloc(SIZE_MAX / 2, 4) == NULL, "count * size overflow is refused");
    Check(am_malloc(SIZE_MAX - 4) == NULL, "a size that wraps is refused");
}

void Realloc()
{
    void *p = am_realloc(NULL, 40);
    Check(p != NULL, "realloc(NULL) allocates");
    Fill(p, 40, 3);
    const size_t steps[] = { 41, 300, 9000, 70000, 2000000, 9000000 };
    size_t size = 40;
    for (size_t next : steps) {
        p = am_realloc(p, next);
        Check(p != NULL && Holds(p, size, 3), "growing keeps the contents");
        Fill(p, next, 3);
        size = next;
    }
    Check(am_realloc(p, 10) == p, "shrinking stays in place");
    Check(am_realloc(p, 0) == NULL, "realloc to 0 frees");
    am_free(NULL);
    Consistent("after realloc");
}

void ForeignAndDoubleFreeAreLeftAlone()
{
    uint32_t buffer[16] = { 0 };
    Stats();
    am_free(&buffer[8]);
    Check(am_realloc(&buffer[8], 100) == NULL, "realloc of a foreign pointer fails");
    void *p = am_malloc(50000);
    am_free(p);
    am_free(p);                     // second free of a region block is ignored
    Check(Stats().frees == 1, "foreign and double frees are not counted");
    Consistent("after a double free");
}

void ExitReturnsEverything()
{
    void *a = am_malloc(10);
    void *b = am_malloc(100000);
    void *c = am_malloc(kChunk * 2);
    (void)a;
    am_free(b);
    amiga_malloc_exit();
    Check(s_system.empty(), "every system block is returned at exit");
    am_free(c);     // ignored after the exit
    Check(s_system.empty(), "free after exit does nothing");
    am_host_reopen();
}

} // namespace

int main()
{
    EveryBoundary();
    ManyBlocksDoNotOverlap();
    ReuseNeedsNoSystemCall();
    FreedNeighboursMerge();
    OversizedChunkGoesBack();
    MemoryGoesBack();
    ChunksAreFew();
    FailureIsReported();
    CallocZeroesAndChecksOverflow();
    Realloc();
    ForeignAndDoubleFreeAreLeftAlone();
    ExitReturnsEverything();
    if (failures == 0)
        std::printf("amiga_malloc: all checks passed (alignment %u)\n", (unsigned)AMIGA_MALLOC_ALIGN);
    return failures == 0 ? 0 : 1;
}
