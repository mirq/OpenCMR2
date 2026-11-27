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
}

namespace {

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

const size_t kBoundaries[] = { 0, 1, 15, 16, 17, 31, 32, 33, 255, 256, 257, 320, 321, 4096, 4097, 8191, 8192,
                               8193, 10240, 10241, 35628, 44888, 65974, 524288, 1048575, 1048576, 1048577,
                               3000000 };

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
    for (void *p : blocks)
        am_free(p);
}

void ManyBlocksDoNotOverlap()
{
    std::vector<std::pair<void *, size_t> > live;
    unsigned long state = 7;
    for (int i = 0; i < 20000; i++) {
        state = state * 1103515245u + 12345u;
        if (!live.empty() && (state >> 8) % 3 == 0) {
            size_t k = (state >> 16) % live.size();
            Check(Holds(live[k].first, live[k].second, (unsigned)live[k].second), "contents survive");
            am_free(live[k].first);
            live[k] = live.back();
            live.pop_back();
        } else {
            size_t size = (state >> 16) % ((state & 15) == 0 ? 90000 : 700);
            void *p = am_malloc(size);
            Check(p != NULL && Aligned(p), "churn allocation");
            Fill(p, size, (unsigned)size);
            live.push_back(std::make_pair(p, size));
        }
    }
    for (auto &b : live) {
        Check(Holds(b.first, b.second, (unsigned)b.second), "contents survive to the end");
        am_free(b.first);
    }
}

void ReuseNeedsNoSystemCall()
{
    void *small = am_malloc(100);
    void *medium = am_malloc(44888);
    am_free(small);
    am_free(medium);
    Stats();
    Check(am_malloc(100) == small, "a small block comes back");
    Check(am_malloc(44888) == medium, "a medium block comes back");
    AmigaMallocStats stats = Stats();
    Check(stats.systemAllocs == 0 && stats.systemFrees == 0, "reuse makes no system call");
    Check(stats.mediumReused == 1, "the medium reuse is counted");
    Check(stats.allocs == 2, "allocations are counted");
    am_free(small);
    am_free(medium);
}

void LargeGoesBack()
{
    Stats();
    void *p = am_malloc(5u * 1024u * 1024u);
    am_free(p);
    AmigaMallocStats stats = Stats();
    Check(stats.systemAllocs == 1 && stats.systemFrees == 1, "a large block goes straight back");
}

void RetainedStaysBelowCap()
{
    std::vector<void *> blocks;
    for (int i = 0; i < 80; i++)
        blocks.push_back(am_malloc(900000));
    for (void *p : blocks)
        am_free(p);
    AmigaMallocStats stats = Stats();
    Check(stats.retainedBytes <= 32u * 1024u * 1024u, "kept blocks stay within the cap");
    Check(stats.retainedBytes > 28u * 1024u * 1024u, "and the cap is used");
    Check(stats.systemFrees > 0, "blocks past the cap go back");
}

void FailureReturnsKeptBlocksFirst()
{
    void *kept = am_malloc(500000);
    am_free(kept);
    Stats();
    s_systemLimit = SystemBytes() + 100000;
    void *p = am_malloc(700000);    // fits only once the kept blocks go back
    Check(p != NULL, "kept blocks are returned when the system is out of memory");
    Check(Stats().retainedBytes == 0, "nothing stays kept after that");
    am_free(p);
    s_systemLimit = SystemBytes() + 10;
    Check(am_malloc(3000000) == NULL, "out of memory returns NULL");
    s_systemLimit = SIZE_MAX;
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
    const size_t steps[] = { 41, 300, 9000, 70000, 2000000 };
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
}

void ForeignPointerIsLeftAlone()
{
    uint32_t buffer[16] = { 0 };
    Stats();
    am_free(&buffer[8]);
    Check(am_realloc(&buffer[8], 100) == NULL, "realloc of a foreign pointer fails");
    Check(Stats().frees == 0, "a foreign pointer is not freed");
}

void ExitReturnsEverything()
{
    void *a = am_malloc(10);
    void *b = am_malloc(100000);
    void *c = am_malloc(4000000);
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
    LargeGoesBack();
    RetainedStaysBelowCap();
    FailureReturnsKeptBlocksFirst();
    CallocZeroesAndChecksOverflow();
    Realloc();
    ForeignPointerIsLeftAlone();
    ExitReturnsEverything();
    if (failures == 0)
        std::printf("amiga_malloc: all checks passed (alignment %u)\n", (unsigned)AMIGA_MALLOC_ALIGN);
    return failures == 0 ? 0 : 1;
}
