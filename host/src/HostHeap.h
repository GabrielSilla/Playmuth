#pragma once
#include <cstddef>

// The host's allocator: every C++ allocation (operator new), the engine's
// process heap and the msvcrt of the loaded DLLs go through it. The console
// title's malloc refused blocks of a few MiB (titles 0.21-0.26: bad_alloc
// reading a 5.9 MB DLL, E_OUTOFMEMORY from vkd3d-proton, and an abort in
// CreateCompatibleBitmap for the launcher's 8 MB bitmap), and later ran out
// altogether (title 0.47). No block comes from it: blocks of MappedFrom bytes
// or more are mapped on their own (direct memory on the console), smaller
// ones come from the host's arenas (HostHeap.cpp).
// Every block has a 32-byte header in front of it, so it can be freed, sized
// and moved without a table.
namespace azimuth {
constexpr size_t MappedFrom=1u<<20;
// `alignment` a power of two up to 4096 (at least 16 is used). Null when out of memory.
void* heapAlloc(size_t size,size_t alignment,bool zero) noexcept;
void heapFree(void* block) noexcept;
// The bytes a block can hold (its requested size or more).
size_t heapUsable(const void* block) noexcept;
// Blocks that malloc refused and mmap served, for the log.
size_t heapFallbacks() noexcept;
// Bytes the allocator holds in its own mmap blocks now.
size_t heapMappedBytes() noexcept;
// What the allocator holds, by state (title 1.57, the memory report). Arena
// bytes are class sizes: `arenaRequested` is what callers asked for of the
// live ones. Freed blocks wait in the quarantine, then on their class's free
// list, where only a block of the same class can take them again.
struct HeapStats {
    size_t arenaChunks=0,arenaLive=0,arenaRequested=0,arenaQuarantine=0,arenaFree=0,arenaAbandoned=0;
    size_t largeBytes=0,largeCount=0,corruptions=0;
    // Title 1.58: the pages of free blocks given back (counted in arenaFree
    // too), blocks committed again, blocks and space taken from other shards,
    // chunks built from several pieces of direct memory.
    size_t arenaReleased=0,releasedBlocks=0,recommits=0,releaseFailures=0,recommitFailures=0,stolenBlocks=0,stolenSpace=0,piecedChunks=0;
    // Title 1.60: the page reserve now (direct memory the heap keeps for its
    // next commits), and the bytes it gave, kept, and asked of the kernel.
    size_t reserveBytes=0,reserveReused=0,reserveKept=0,kernelPages=0;
    size_t freeClassSize[4]{},freeClassBytes[4]{};   // the classes with the most free bytes
    size_t liveClassSize[4]{},liveClassBytes[4]{};   // the classes with the most live bytes
};
HeapStats heapStats() noexcept;
// The console's whole direct memory pool (0 on Linux).
size_t directMemoryTotal() noexcept;
// The largest free range of the console's direct memory (0 on Linux).
size_t directMemoryFree() noexcept;
size_t releaseCachedPages(size_t requested) noexcept;
// Direct memory allocated by the whole process (title 1.40: the largest free
// run alone cannot tell fragmentation from exhaustion), 0 when unknown.
// `complete` false when the walk of the ranges stopped at its bound.
size_t directMemoryUsed(bool* complete=nullptr) noexcept;
}
