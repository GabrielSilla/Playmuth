#include "HostHeap.h"
#include "GuestThreads.h"
#include "win32/Win32.h"
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <algorithm>
#include <new>
#include <sys/mman.h>

#if !defined(__linux__)
extern "C" {
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(int64_t searchStart,int64_t searchEnd,size_t length,size_t alignment,int type,int64_t* physical);
int sceKernelMapDirectMemory(void** address,size_t length,int protection,int flags,int64_t physical,size_t alignment);
int sceKernelMunmap(void* address,size_t length);
int sceKernelReleaseDirectMemory(int64_t physical,size_t length);
int sceKernelAvailableDirectMemorySize(int64_t searchStart,int64_t searchEnd,size_t alignment,int64_t* physical,size_t* size);
int sceKernelDirectMemoryQuery(int64_t offset,int flags,void* info,size_t infoSize);
int sceKernelReserveVirtualRange(void** address,size_t length,int flags,size_t alignment);
}
#endif

namespace azimuth {
namespace {
constexpr size_t HeaderSize=32,PageSize=16384;
constexpr uint64_t MagicSystem=0xA21A07C0FFEE0001ull,MagicMapped=0xA21A07C0FFEE0002ull,MagicDirect=0xA21A07C0FFEE0003ull,
                   MagicArena=0xA21A07C0FFEE0004ull;
struct Header {uint64_t magic;void* base;size_t total,usable;};
static_assert(sizeof(Header)==HeaderSize,"Header");
std::atomic<size_t> fallbacks{0};
Header* headerOf(const void* block){return reinterpret_cast<Header*>(const_cast<uint8_t*>(static_cast<const uint8_t*>(block))-HeaderSize);}
#if !defined(__linux__)
// Where the host's memory is asked to go on the console: far above where the
// kernel puts mappings by default. The engine wrote a 50 MB table of 10-byte
// records through the arenas at 0x208000000-0x20c000000 (title 0.78); away
// from there, such a write cannot reach the host's own memory.
constexpr uintptr_t ArenaHint=0x6000000000,LargeHint=0x6800000000;
#endif
// Large blocks end where an inaccessible guard of GuardSize begins: a write
// past the end faults at once, in the writer, instead of landing in whatever
// the kernel mapped next (title 0.77: a sweep of 10-byte records ran through
// the arenas, which on the console sit right next to large blocks).
constexpr size_t GuardSize=64u<<10;
void* placeAtEnd(void* base,size_t total,size_t size,size_t alignment,uint64_t magic) {
    auto end=reinterpret_cast<uintptr_t>(base)+total-GuardSize;
    auto at=(end-size)&~(uintptr_t(alignment)-1);
    auto header=reinterpret_cast<Header*>(at-HeaderSize);
    header->magic=magic;header->base=base;header->total=total;header->usable=size;
    if(mprotect(reinterpret_cast<void*>(end),GuardSize,PROT_NONE)!=0) {
        static std::atomic<bool> said{false};
        if(!said.exchange(true)){char text[96];std::snprintf(text,sizeof text,"Alocador do host: guarda depois de bloco grande recusada (errno %d)",errno);win32::log(text);}
    }
    return reinterpret_cast<void*>(at);
}
void* place(void* base,size_t total,size_t size,size_t alignment,uint64_t magic) {
    auto at=(reinterpret_cast<uintptr_t>(base)+HeaderSize+alignment-1)&~(uintptr_t(alignment)-1);
    auto header=reinterpret_cast<Header*>(at-HeaderSize);
    header->magic=magic;header->base=base;header->total=total;header->usable=size;
    return reinterpret_cast<void*>(at);
}
std::atomic<size_t> mappedBytes{0};
// The memory report (title 1.57): large blocks alive, and what the arenas
// hold, by state.
std::atomic<size_t> largeBytes{0},largeCount{0};
std::atomic<size_t> arenaLive{0},arenaRequested{0},arenaQuarantine{0},arenaFree{0},arenaAbandoned{0},arenaChunkBytes{0};
// The first 300 large blocks, with the engine thread that asked (0: a host thread).
std::atomic<unsigned> reported{0};
void report(size_t total,const char* where) {
    if(reported.fetch_add(1)>=300&&total<(64u<<20))return;
    char text[160];std::snprintf(text,sizeof text,"Alocador do host: bloco de %zu KiB em %s pela thread %u (total grande %zu MiB)",
                                 total>>10,where,currentGuestThreadId(),mappedBytes.load()>>20);
    win32::log(text);
}
#if !defined(__linux__)
// The console title has 448 MiB of flexible memory (what mmap and malloc draw
// from) and the system ends it, with no signal, when that runs out (title
// 0.45: 215 MiB of large blocks within a second of the launcher, then the
// end). Large blocks come from direct memory, the console's big pool, mapped
// CPU read-write and write-back cached; the physical address is kept in the
// first 16 bytes of the mapping, in front of the header.
constexpr size_t DirectGranularity=64u<<10;
constexpr int DirectWriteBack=0,CpuReadWrite=0x03;
void* direct(size_t size,size_t alignment) {
    size_t total=(size+alignment+HeaderSize+16+DirectGranularity-1)/DirectGranularity*DirectGranularity+GuardSize;
    if(total<size)return nullptr;
    static const size_t pool=[]{
        size_t size=sceKernelGetDirectMemorySize();
        char text[96];std::snprintf(text,sizeof text,"Memoria direta do titulo: %zu MiB",size>>20);win32::log(text);
        return size;
    }();
    int64_t physical=0;
    if(int error=sceKernelAllocateDirectMemory(0,int64_t(pool),total,DirectGranularity,DirectWriteBack,&physical);error<0) {
        static std::atomic<unsigned> failures{0};
        if(failures++<10){char text[128];std::snprintf(text,sizeof text,"Alocador do host: memoria direta recusou %zu KiB (0x%x)",total>>10,unsigned(error));win32::log(text);}
        return nullptr;
    }
    void* base=reinterpret_cast<void*>(LargeHint);
    if(int error=sceKernelMapDirectMemory(&base,total,CpuReadWrite,0,physical,DirectGranularity);error<0) {
        char text[128];std::snprintf(text,sizeof text,"Alocador do host: mapear %zu KiB de memoria direta falhou (0x%x)",total>>10,unsigned(error));win32::log(text);
        sceKernelReleaseDirectMemory(physical,total);return nullptr;
    }
    std::memcpy(base,&physical,sizeof physical);
    auto block=placeAtEnd(base,total,size,alignment,MagicDirect);
    std::memset(block,0,size);   // as mmap's pages are: callers may rely on it
    mappedBytes.fetch_add(total);largeBytes.fetch_add(total);largeCount.fetch_add(1);
    report(total,"memoria direta");
    return block;
}
#endif
void* mapped(size_t size,size_t alignment) {
#if !defined(__linux__)
    if(void* block=direct(size,alignment))return block;
#endif
    size_t total=(size+alignment+HeaderSize+PageSize-1)/PageSize*PageSize+GuardSize;
    if(total<size)return nullptr;
    void* base=mmap(nullptr,total,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);
    if(base==MAP_FAILED)return nullptr;
    mappedBytes.fetch_add(total);largeBytes.fetch_add(total);largeCount.fetch_add(1);
    report(total,"mmap");
    return placeAtEnd(base,total,size,alignment,MagicMapped);   // the kernel zero-fills it
}

// Blocks under MappedFrom come from the host's own arenas, never from the
// title's malloc: that heap is small and fixed, the system's own code needs it
// (title 0.47: once the engine's small blocks had exhausted it, malloc refused
// 64 KiB and pthread_create no longer returned), and it is what the launcher
// froze on since title 0.35. Arenas are 64 MiB chunks of direct memory (mmap
// on Linux). The regular classes use 16-byte steps to 256, then four per
// doubling. A freed block goes to its class's list.
constexpr size_t ArenaChunk=64u<<20;
// A 128 KiB read-cache buffer plus its header and alignment would otherwise
// occupy 160 KiB. Keep the stride a multiple of the cache's 64-byte alignment.
constexpr size_t CompactSize=(128u<<10)+128;
constexpr unsigned CompactClass=68,Classes=CompactClass+1;
// Shards: each thread uses one of 16 arenas, each with its own lock (title
// 0.49: the 15 threads compiling the launcher's pipelines spent their time in
// malloc and free, all waiting on one lock, and the launcher with them).
constexpr unsigned Shards=16;
unsigned classOf(size_t total) {
    if(total<=256)return unsigned((total+15)/16)-1;
    if(total>(128u<<10)&&total<=CompactSize)return CompactClass;
    unsigned bits=63-unsigned(__builtin_clzll(total-1));
    return 16+(bits-8)*4+unsigned(((total-1)>>(bits-2))&3);
}
size_t classSize(unsigned index) {
    if(index<16)return size_t(index+1)*16;
    if(index==CompactClass)return CompactSize;
    unsigned bits=8+(index-16)/4,step=(index-16)%4;
    return (size_t(1)<<bits)+(step+1)*((size_t(1)<<bits)/4);
}
// Freed blocks wait in a quarantine of QuarantineSize before they can be
// given out again, as freed memory does on Windows' heap in practice: a late
// write by the engine then lands in a block nobody uses yet.
constexpr unsigned QuarantineSize=4096;
struct Arena {
    std::mutex lock;
    void* lists[Classes]{};
    uint8_t* next=nullptr;uint8_t* end=nullptr;
    void* waiting[QuarantineSize]{};uint8_t waitingClass[QuarantineSize]{};unsigned waitingNext=0;
};
Arena arenas[Shards];
std::atomic<size_t> classFree[Classes];   // bytes on each class's free lists, all shards
std::atomic<size_t> classLive[Classes];   // bytes of each class given out and not freed
std::atomic<unsigned> chunks{0};
unsigned shardOfThread() {
    auto self=reinterpret_cast<uintptr_t>(pthread_self());
    return unsigned(((self>>4)*0x9E3779B97F4A7C15ull)>>60)%Shards;
}
// Free blocks of ReleaseFrom bytes or more give their memory back (title
// 1.58: Forza Horizon 3 kept 2.3 GB free on the lists of its 160-768 KiB
// classes, more than it had alive, until the 12 GiB ran out): the whole
// pages inside such a block, past the page that holds its header and list
// words, are released when it leaves the quarantine, and committed again when
// the block is given out. Its header stays readable, so a block freed twice
// is still told apart.
constexpr size_t ReleaseFrom=64u<<10;
std::atomic<size_t> arenaReleased{0},releasedBlocks{0},recommits{0},releaseFailures{0},recommitFailures{0},stolenBlocks{0},stolenSpace{0},piecedChunks{0};
// Title 1.60: the page reserve (below), and the pages it gave and took.
std::atomic<size_t> reserveBytes{0},reserveReused{0},reserveKept{0},kernelPages{0};
void interiorOf(const void* raw,size_t size,uintptr_t& from,uintptr_t& to) {
    auto at=reinterpret_cast<uintptr_t>(raw);
    from=(at+HeaderSize+PageSize-1)&~uintptr_t(PageSize-1);
    to=(at+size)&~uintptr_t(PageSize-1);
    if(to<from)to=from;
}
#if !defined(__linux__)
// The direct memory behind each page of each arena chunk: a chunk starts as
// one allocation, or several when no 64 MiB run is free; a page committed
// again has its own. -1 for a page released. The tables come from mmap: the
// allocator cannot use itself here (its shard lock is held).
constexpr int MapFixed=0x10;
constexpr unsigned MaxChunks=256,ChunkPages=unsigned(ArenaChunk/PageSize);
struct ChunkTable {uintptr_t base;int64_t physical[ChunkPages];};
ChunkTable* chunkTables[MaxChunks];
unsigned chunkTableCount=0;
std::mutex pageLock;   // after a shard's lock, never before it
ChunkTable* tableOf(uintptr_t at) {
    for(unsigned n=0;n<chunkTableCount;++n)if(at-chunkTables[n]->base<ArenaChunk)return chunkTables[n];
    return nullptr;
}
// The page reserve (title 1.60): pages released from free blocks keep their
// direct memory here, up to ReserveCap, and blocks committed again take
// theirs from it first. In 1.58 each release went back to the kernel and each
// commit asked it for new pages, wherever they were free: 117 thousand
// commits in four minutes of Forza Horizon 3, small pieces scattered through
// the pool, and its largest free run fell from 1920 to 562 MiB in 26 minutes.
// Runs of physical memory, the last ones given first; pageLock held.
constexpr size_t ReserveCap=256u<<20;
constexpr unsigned ReserveRuns=16384;
struct PageRun {int64_t physical;size_t length;};
PageRun reserveRun[ReserveRuns];
unsigned reserveCount=0;
size_t reserveTotal=0;
// Keeps [physical, +length) in the reserve; false when it is full.
bool keepPages(int64_t physical,size_t length) {
    if(reserveTotal+length>ReserveCap)return false;
    if(reserveCount&&reserveRun[reserveCount-1].physical+int64_t(reserveRun[reserveCount-1].length)==physical)reserveRun[reserveCount-1].length+=length;
    else if(reserveCount<ReserveRuns)reserveRun[reserveCount++]={physical,length};
    else return false;
    reserveTotal+=length;reserveBytes.store(reserveTotal,std::memory_order_relaxed);reserveKept.fetch_add(length/PageSize,std::memory_order_relaxed);
    return true;
}
// Up to `length` bytes from the reserve, the most recent run first.
size_t takePages(size_t length,int64_t& physical) {
    if(!reserveCount)return 0;
    auto& run=reserveRun[reserveCount-1];
    size_t piece=std::min(length,run.length);
    physical=run.physical+int64_t(run.length-piece);   // from the run's end: the rest stays one run
    run.length-=piece;
    if(!run.length)--reserveCount;
    reserveTotal-=piece;reserveBytes.store(reserveTotal,std::memory_order_relaxed);reserveReused.fetch_add(piece/PageSize,std::memory_order_relaxed);
    return piece;
}
bool reserveAgain(uintptr_t at,size_t length) {
    void* address=reinterpret_cast<void*>(at);
    if(sceKernelReserveVirtualRange(&address,length,MapFixed,PageSize)>=0&&address==reinterpret_cast<void*>(at))return true;
    static std::atomic<unsigned> said{0};
    if(said++<10){char text[128];std::snprintf(text,sizeof text,"Alocador do host: reservar de novo %zu KiB em %p falhou",length>>10,reinterpret_cast<void*>(at));win32::log(text);}
    return false;
}
// Maps direct memory, read-write, over the reserved [at, at+length): pages
// of the reserve first, then one allocation when a run that large is free,
// otherwise several. `physical`
// gets each page's address. False, with the range reserved again, when the
// pool cannot cover it.
bool mapPieces(uintptr_t at,size_t length,int64_t* physical) {
    static const int64_t pool=int64_t(sceKernelGetDirectMemorySize());
    size_t done=0;
    auto undo=[&]{
        if(done)sceKernelMunmap(reinterpret_cast<void*>(at),done);
        for(size_t page=0;page<done/PageSize;) {
            size_t run=1;
            while(page+run<done/PageSize&&physical[page+run]==physical[page]+int64_t(run*PageSize))++run;
            sceKernelReleaseDirectMemory(physical[page],run*PageSize);
            for(size_t n=0;n<run;++n)physical[page+n]=-1;
            page+=run;
        }
        reserveAgain(at,length);
    };
    while(done<length) {
        size_t piece=length-done;int64_t start=0;
        if(size_t kept=takePages(piece,start))piece=kept;
        else if(sceKernelAllocateDirectMemory(0,pool,piece,PageSize,DirectWriteBack,&start)>=0)kernelPages.fetch_add(piece/PageSize,std::memory_order_relaxed);
        else {
            bool got=false;
            // Another thread may take the run between the query and the allocation.
            for(int attempt=0;attempt<4&&!got;++attempt) {
                int64_t where=0;size_t largest=0;
                if(sceKernelAvailableDirectMemorySize(0,pool,PageSize,&where,&largest)<0)largest=0;
                piece=std::min(length-done,largest/PageSize*PageSize);
                if(!piece)break;
                got=sceKernelAllocateDirectMemory(0,pool,piece,PageSize,DirectWriteBack,&start)>=0;
            }
            if(!got){undo();return false;}
            kernelPages.fetch_add(piece/PageSize,std::memory_order_relaxed);
        }
        void* address=reinterpret_cast<void*>(at+done);
        sceKernelMunmap(address,piece);   // the reservation
        if(sceKernelMapDirectMemory(&address,piece,CpuReadWrite,MapFixed,start,PageSize)<0||address!=reinterpret_cast<void*>(at+done)) {
            sceKernelReleaseDirectMemory(start,piece);undo();return false;
        }
        for(size_t n=0;n<piece/PageSize;++n)physical[done/PageSize+n]=start+int64_t(n*PageSize);
        done+=piece;
    }
    return true;
}
#endif
// Gives the memory of [from, to) back; the addresses stay reserved.
bool releasePages(uintptr_t from,uintptr_t to) {
#if defined(__linux__)
    return madvise(reinterpret_cast<void*>(from),to-from,MADV_DONTNEED)==0;
#else
    std::lock_guard<std::mutex> guard(pageLock);
    auto table=tableOf(from);
    if(!table)return false;   // a chunk from flexible memory: kept
    if(sceKernelMunmap(reinterpret_cast<void*>(from),to-from)<0)return false;
    auto first=(from-table->base)/PageSize,last=(to-table->base)/PageSize;
    for(auto page=first;page<last;) {
        size_t run=1;
        while(page+run<last&&table->physical[page+run]==table->physical[page]+int64_t(run*PageSize))++run;
        if(table->physical[page]<0||keepPages(table->physical[page],run*PageSize)){}   // kept for the next commit
        else if(sceKernelReleaseDirectMemory(table->physical[page],run*PageSize)<0) {
            // One page at a time, as Memory.cpp falls back.
            for(size_t n=0;n<run;++n)if(sceKernelReleaseDirectMemory(table->physical[page+n],PageSize)<0)releaseFailures.fetch_add(1);
        }
        for(size_t n=0;n<run;++n)table->physical[page+n]=-1;
        page+=run;
    }
    reserveAgain(from,to-from);
    return true;
#endif
}
// Commits [from, to) again, zeroed or not. False when out of memory.
bool commitPages(uintptr_t from,uintptr_t to) {
#if defined(__linux__)
    (void)from;(void)to;return true;   // madvise'd pages come back on use
#else
    std::lock_guard<std::mutex> guard(pageLock);
    auto table=tableOf(from);
    if(!table)return false;
    return mapPieces(from,to-from,table->physical+(from-table->base)/PageSize);
#endif
}
void* newChunk() {
#if !defined(__linux__)
    static const size_t pool=sceKernelGetDirectMemorySize();
    std::lock_guard<std::mutex> guard(pageLock);
    if(chunkTableCount<MaxChunks) {
        void* tableMemory=mmap(nullptr,sizeof(ChunkTable),PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);
        if(tableMemory!=MAP_FAILED) {
            auto table=static_cast<ChunkTable*>(tableMemory);
            int64_t physical=0;void* base=reinterpret_cast<void*>(ArenaHint);
            if(sceKernelAllocateDirectMemory(0,int64_t(pool),ArenaChunk,ArenaChunk,DirectWriteBack,&physical)>=0) {
                if(sceKernelMapDirectMemory(&base,ArenaChunk,CpuReadWrite,0,physical,ArenaChunk)>=0) {
                    table->base=reinterpret_cast<uintptr_t>(base);
                    for(unsigned n=0;n<ChunkPages;++n)table->physical[n]=physical+int64_t(n)*int64_t(PageSize);
                    chunkTables[chunkTableCount++]=table;return base;
                }
                sceKernelReleaseDirectMemory(physical,ArenaChunk);
            }
            // No free 64 MiB run (released pages come back scattered): the
            // chunk is built from smaller ones, at addresses reserved first.
            void* reserved=reinterpret_cast<void*>(ArenaHint);
            if(sceKernelReserveVirtualRange(&reserved,ArenaChunk,0,ArenaChunk)>=0) {
                table->base=reinterpret_cast<uintptr_t>(reserved);
                if(mapPieces(table->base,ArenaChunk,table->physical)) {
                    if(piecedChunks.fetch_add(1)<10){char text[128];std::snprintf(text,sizeof text,"Alocador do host: arena montada com pedacos de memoria direta em %p",reserved);win32::log(text);}
                    chunkTables[chunkTableCount++]=table;return reserved;
                }
                sceKernelMunmap(reserved,ArenaChunk);
            }
            munmap(tableMemory,sizeof(ChunkTable));
        }
    }
#endif
    void* base2=mmap(nullptr,ArenaChunk,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);
    return base2==MAP_FAILED?nullptr:base2;
}
// A freed block: MagicFree where a header's magic is (MagicReleased once its
// pages went back), the next free block, and a check word tied to both
// addresses. A block written after it was freed fails the check (title 0.72:
// a corrupted list made the next allocation read 0x33c3095a6f80 and fault);
// its list is then dropped and the log names the block. A block freed twice
// still carries one of the two marks.
constexpr uint64_t MagicFree=0xA21A07C0FFEE00F0ull,MagicReleased=0xA21A07C0FFEE00F1ull,CheckKey=0x5bd1e9955bd1e995ull;
uint64_t checkOf(const void* raw,const void* next){return reinterpret_cast<uint64_t>(raw)^reinterpret_cast<uint64_t>(next)^CheckKey;}
bool freeMark(uint64_t magic){return magic==MagicFree||magic==MagicReleased;}
std::atomic<unsigned> corruptions{0};
// The head of a's list for `index`, with a's lock held; `released` when its
// pages went back. A broken list is dropped and its head left in `broken`.
void* takeFree(Arena& a,unsigned index,size_t size,void*& broken,bool& released) {
    void* head=a.lists[index];
    if(!head)return nullptr;
    uint64_t words[3];std::memcpy(words,head,sizeof words);
    auto next=reinterpret_cast<void*>(words[1]);
    if(freeMark(words[0])&&words[2]==checkOf(head,next)) {
        a.lists[index]=next;released=words[0]==MagicReleased;
        // For aligned allocations the new header may start after the list
        // marker. A stale marker makes toArena reject the next valid free.
        std::memset(head,0,sizeof(uint64_t));
        arenaFree.fetch_sub(size,std::memory_order_relaxed);classFree[index].fetch_sub(size,std::memory_order_relaxed);
        return head;
    }
    if(!broken)broken=head;
    a.lists[index]=nullptr;
    return nullptr;
}
void* takeSpace(Arena& a,size_t size) {
    if(!a.next||size_t(a.end-a.next)<size)return nullptr;
    void* raw=a.next;a.next+=size;return raw;
}
// Puts a free block on a's list, with a's lock held.
void pushFree(Arena& a,void* raw,unsigned index,bool released) {
    void* next=a.lists[index];
    uint64_t fresh[3]={released?MagicReleased:MagicFree,reinterpret_cast<uint64_t>(next),checkOf(raw,next)};
    std::memcpy(raw,fresh,sizeof fresh);a.lists[index]=raw;
    arenaFree.fetch_add(classSize(index),std::memory_order_relaxed);classFree[index].fetch_add(classSize(index),std::memory_order_relaxed);
}
// A raw block of class `index`: from the calling thread's shard, then from
// any other shard's free list or unused space (title 1.58: a thread whose
// shard had none took a new 64 MiB chunk while the other fifteen held free
// blocks of that very class; the engine's thread pool keeps starting threads
// that land on any shard), and only then from a new chunk. One shard's lock
// at a time.
void* fromArena(size_t total,unsigned& index,unsigned& shard) {
    index=classOf(total);
    if(index>=Classes)return nullptr;
    size_t size=classSize(index);
    shard=shardOfThread();
    auto& a=arenas[shard];
    unsigned grown=0;void* raw=nullptr;void* broken=nullptr;int guardRefused=0;bool released=false;
    {
        std::lock_guard<std::mutex> guard(a.lock);
        raw=takeFree(a,index,size,broken,released);
        if(!raw)raw=takeSpace(a,size);
    }
    for(unsigned k=1;k<Shards&&!raw;++k) {
        auto& other=arenas[(shard+k)%Shards];
        std::lock_guard<std::mutex> guard(other.lock);
        if((raw=takeFree(other,index,size,broken,released)))stolenBlocks.fetch_add(1,std::memory_order_relaxed);
    }
    for(unsigned k=1;k<Shards&&!raw;++k) {
        auto& other=arenas[(shard+k)%Shards];
        std::lock_guard<std::mutex> guard(other.lock);
        if((raw=takeSpace(other,size)))stolenSpace.fetch_add(1,std::memory_order_relaxed);
    }
    if(!raw) {
        std::lock_guard<std::mutex> guard(a.lock);
        raw=takeFree(a,index,size,broken,released);   // freed meanwhile
        if(!raw)raw=takeSpace(a,size);
        if(!raw) {
            auto chunk=static_cast<uint8_t*>(newChunk());
            if(!chunk)return nullptr;
            // Each arena ends in an inaccessible guard: a write running
            // through it (title 0.79: the engine's 10-byte records followed
            // the arenas wherever they were) faults in the writer.
            if(mprotect(chunk+ArenaChunk-GuardSize,GuardSize,PROT_NONE)!=0)guardRefused=errno;
            if(a.next)arenaAbandoned.fetch_add(size_t(a.end-a.next),std::memory_order_relaxed);   // the old chunk's tail, too small
            a.next=chunk;a.end=chunk+ArenaChunk-GuardSize;grown=chunks.fetch_add(1)+1;
            mappedBytes.fetch_add(ArenaChunk);arenaChunkBytes.fetch_add(ArenaChunk);
            raw=takeSpace(a,size);
        }
    }
    if(released) {
        uintptr_t from,to;interiorOf(raw,size,from,to);
        if(!commitPages(from,to)) {
            // Out of memory: the block goes back, still released.
            {std::lock_guard<std::mutex> guard(a.lock);pushFree(a,raw,index,true);}
            if(recommitFailures.fetch_add(1)<10){char text[128];std::snprintf(text,sizeof text,"Alocador do host: memoria direta esgotada ao reusar bloco de %zu KiB",size>>10);win32::log(text);}
            return nullptr;
        }
        arenaReleased.fetch_sub(to-from,std::memory_order_relaxed);releasedBlocks.fetch_sub(1,std::memory_order_relaxed);
        mappedBytes.fetch_add(to-from);recommits.fetch_add(1,std::memory_order_relaxed);
    }
    arenaLive.fetch_add(size,std::memory_order_relaxed);classLive[index].fetch_add(size,std::memory_order_relaxed);
    // Who took the new chunk (title 1.57: Forza Horizon 3 took one every
    // 53 s of play until the 12 GiB ran out): thread, class, shard and callers.
    if(grown){char text[240];std::snprintf(text,sizeof text,"Alocador do host: arena %u de 64 MiB em %p%s; pedida pela thread %u, classe de %zu bytes, shard %u; chamado de",
                                         grown,raw,guardRefused?" (guarda recusada pelo kernel)":"",currentGuestThreadId(),size,shard);
              win32::log(text+win32::codeCallers());}
    if(broken&&corruptions.fetch_add(1)<20) {
        // What was written there: its first 48 bytes, in hex and as text.
        uint8_t bytes[48];std::memcpy(bytes,broken,sizeof bytes);
        char hexText[3*48+1],ascii[49];
        for(unsigned n=0;n<48;++n){std::snprintf(hexText+3*n,4,"%02x ",bytes[n]);ascii[n]=bytes[n]>=32&&bytes[n]<127?char(bytes[n]):'.';}
        ascii[48]=0;
        char text[400];std::snprintf(text,sizeof text,"Alocador do host: bloco livre %p (classe de %zu bytes) foi escrito depois do free; lista descartada (thread %u): %s|%s|",
                                     broken,size,currentGuestThreadId(),hexText,ascii);
        win32::log(text);
    }
    return raw;
}
// False for a block already free (freed twice): it stays out of the list.
// The block enters the quarantine; the oldest one there goes to its list,
// its pages given back when it is ReleaseFrom bytes or more.
bool toArena(void* raw,unsigned index,unsigned shard) {
    auto& a=arenas[shard%Shards];
    std::lock_guard<std::mutex> guard(a.lock);
    uint64_t words[3];std::memcpy(words,raw,sizeof words);
    if(freeMark(words[0])&&words[2]==checkOf(raw,reinterpret_cast<void*>(words[1])))return false;
    uint64_t marked[3]={MagicFree,0,checkOf(raw,nullptr)};
    std::memcpy(raw,marked,sizeof marked);
    arenaLive.fetch_sub(classSize(index),std::memory_order_relaxed);classLive[index%Classes].fetch_sub(classSize(index),std::memory_order_relaxed);arenaQuarantine.fetch_add(classSize(index),std::memory_order_relaxed);
    auto slot=a.waitingNext;a.waitingNext=(slot+1)%QuarantineSize;
    void* oldest=a.waiting[slot];unsigned oldestClass=a.waitingClass[slot];
    a.waiting[slot]=raw;a.waitingClass[slot]=uint8_t(index);
    if(oldest) {
        auto bytes=classSize(oldestClass);
        arenaQuarantine.fetch_sub(bytes,std::memory_order_relaxed);
        bool released=false;
        if(bytes>=ReleaseFrom) {
            uintptr_t from,to;interiorOf(oldest,bytes,from,to);
            if(to>from&&releasePages(from,to)) {
                released=true;
                arenaReleased.fetch_add(to-from,std::memory_order_relaxed);releasedBlocks.fetch_add(1,std::memory_order_relaxed);mappedBytes.fetch_sub(to-from);
            }
        }
        pushFree(a,oldest,oldestClass,released);
    }
    return true;
}
}
size_t releaseCachedPages(size_t requested) noexcept {
#if defined(__linux__)
    (void)requested;
    return 0;
#else
    if(!requested)return 0;
    std::lock_guard<std::mutex> guard(pageLock);
    // Only unmapped pages belong to this reserve. On GPU OOM, join adjacent
    // runs before returning memory: scattered pages cannot back one surface.
    std::sort(reserveRun,reserveRun+reserveCount,[](PageRun a,PageRun b){return a.physical<b.physical;});
    unsigned merged=0;
    for(unsigned i=0;i<reserveCount;++i) {
        auto run=reserveRun[i];
        if(merged&&reserveRun[merged-1].physical+int64_t(reserveRun[merged-1].length)==run.physical)
            reserveRun[merged-1].length+=run.length;
        else reserveRun[merged++]=run;
    }
    reserveCount=merged;
    // Try the largest spans first. Bound kernel calls under pageLock and
    // keep any pages the kernel refuses to release.
    constexpr unsigned maxRuns=256;
    std::sort(reserveRun,reserveRun+reserveCount,[](PageRun a,PageRun b){return a.length<b.length;});
    const size_t target=(std::min(requested,reserveTotal)+PageSize-1)/PageSize*PageSize;
    size_t released=0;
    unsigned attempts=0;
    for(unsigned i=reserveCount;i && attempts<maxRuns && released<target;++attempts) {
        auto& run=reserveRun[--i];
        const size_t bytes=std::min(run.length,target-released);
        if(sceKernelReleaseDirectMemory(run.physical,bytes)<0)continue;
        released+=bytes;
        run.physical+=int64_t(bytes);
        run.length-=bytes;
        if(!run.length)run=reserveRun[--reserveCount];
    }
    reserveTotal-=released;
    reserveBytes.store(reserveTotal,std::memory_order_relaxed);
    return released;
#endif
}
void* heapAlloc(size_t size,size_t alignment,bool zero) noexcept {
    if(alignment<16)alignment=16;
    if(alignment>4096||(alignment&(alignment-1))||size>(size_t(1)<<44))return nullptr;
    if(size>=MappedFrom)return mapped(size,alignment);
    size_t total=size+alignment+HeaderSize;
    unsigned index=0,shard=0;
    if(void* raw=fromArena(total,index,shard)) {
        void* block=place(raw,classSize(index),size,alignment,MagicArena);
        headerOf(block)->total=index|(size_t(shard)<<8);   // class and shard, for heapFree
        arenaRequested.fetch_add(size,std::memory_order_relaxed);
        if(zero)std::memset(block,0,size);
        return block;
    }
    fallbacks.fetch_add(1);
    return mapped(size,alignment);
}
// A block freed again (title 1.57: 19 thousand during Forza Horizon 3's
// loading), the first ones with who freed it.
void freedTwice(void* block) {
    if(corruptions.fetch_add(1)>=20)return;
    char text[128];std::snprintf(text,sizeof text,"Alocador do host: bloco %p liberado duas vezes (thread %u); chamado de",block,currentGuestThreadId());
    win32::log(text+win32::codeCallers());
}
void heapFree(void* block) noexcept {
    if(!block)return;
    auto header=headerOf(block);
    if(header->magic==MagicMapped){mappedBytes.fetch_sub(header->total);largeBytes.fetch_sub(header->total);largeCount.fetch_sub(1);munmap(header->base,header->total);}
#if !defined(__linux__)
    else if(header->magic==MagicDirect) {
        int64_t physical;std::memcpy(&physical,header->base,sizeof physical);
        size_t total=header->total;void* base=header->base;
        mappedBytes.fetch_sub(total);largeBytes.fetch_sub(total);largeCount.fetch_sub(1);
        // The physical memory goes back only once unmapped: released while still
        // mapped, it could come back as another block that this old address
        // would then alias.
        if(int error=sceKernelMunmap(base,total);error<0) {
            if(corruptions.fetch_add(1)<20){char text[128];std::snprintf(text,sizeof text,"Alocador do host: sceKernelMunmap de %p falhou (0x%x); memoria mantida",base,unsigned(error));win32::log(text);}
        }else if(int released=sceKernelReleaseDirectMemory(physical,total);released<0) {
            if(corruptions.fetch_add(1)<20){char text[128];std::snprintf(text,sizeof text,"Alocador do host: sceKernelReleaseDirectMemory falhou (0x%x)",unsigned(released));win32::log(text);}
        }
    }
#endif
    else if(header->magic==MagicArena) {
        size_t usable=header->usable;
        if(toArena(header->base,unsigned(header->total&0xff),unsigned(header->total>>8)))arenaRequested.fetch_sub(usable,std::memory_order_relaxed);
        else freedTwice(block);
    }
    else if(freeMark(header->magic))freedTwice(block);
    else if(header->magic==MagicSystem)std::free(header->base);
    // Not a block this allocator gave out (no magic in front of it). Nothing of
    // the host uses the title's malloc any more, so this is a pointer freed
    // with the wrong function (a HeapAlloc block given to msvcrt's free, or
    // the other way round): handing it to the title's free wrote that heap's
    // bookkeeping into the arenas. It is logged and left alone.
    else if(corruptions.fetch_add(1)<20) {
        char text[160];std::snprintf(text,sizeof text,"Alocador do host: free de %p, que nao e inicio de bloco (marca %llx), ignorado (thread %u)",
                                     block,static_cast<unsigned long long>(header->magic),currentGuestThreadId());
        win32::log(text);
    }
}
size_t heapUsable(const void* block) noexcept {
    if(!block)return 0;
    auto header=headerOf(block);
    return header->magic==MagicMapped||header->magic==MagicSystem||header->magic==MagicDirect||header->magic==MagicArena?header->usable:0;
}
size_t heapMappedBytes() noexcept{return mappedBytes.load();}
size_t directMemoryTotal() noexcept {
#if defined(__linux__)
    return 0;
#else
    return sceKernelGetDirectMemorySize();
#endif
}
size_t directMemoryFree() noexcept {
#if defined(__linux__)
    return 0;
#else
    int64_t physical=0;size_t size=0;
    if(sceKernelAvailableDirectMemorySize(0,int64_t(sceKernelGetDirectMemorySize()),64u<<10,&physical,&size)<0)return 0;
    return size;
#endif
}
size_t directMemoryUsed(bool* complete) noexcept {
    if(complete)*complete=true;
#if defined(__linux__)
    return 0;
#else
    // Walks the allocated ranges: SCE_KERNEL_DMQ_FIND_NEXT (1) gives the
    // range at or after the offset.
    struct {int64_t start,end;int32_t type;int32_t pad;} info{};
    size_t used=0;int64_t at=0;const int64_t pool=int64_t(sceKernelGetDirectMemorySize());
    // Bounded: it runs on the watchdog thread only. 8192 ranges were too few
    // once the heap gave pages back (title 1.58: 8.3 GB counted for 9.5 known);
    // a walk cut short now says so.
    unsigned n=0;
    for(;n<131072&&at<pool;++n) {
        if(sceKernelDirectMemoryQuery(at,1,&info,sizeof info)!=0||info.end<=info.start||info.end<=at)break;
        used+=size_t(info.end-std::max(info.start,at));at=info.end;
    }
    if(complete&&n==131072)*complete=false;
    return used;
#endif
}
size_t heapFallbacks() noexcept {return fallbacks.load();}
HeapStats heapStats() noexcept {
    HeapStats stats;
    stats.arenaChunks=arenaChunkBytes.load();stats.arenaLive=arenaLive.load();stats.arenaRequested=arenaRequested.load();
    stats.arenaQuarantine=arenaQuarantine.load();stats.arenaFree=arenaFree.load();stats.arenaAbandoned=arenaAbandoned.load();
    stats.largeBytes=largeBytes.load();stats.largeCount=largeCount.load();stats.corruptions=corruptions.load();
    stats.arenaReleased=arenaReleased.load();stats.releasedBlocks=releasedBlocks.load();stats.recommits=recommits.load();
    stats.releaseFailures=releaseFailures.load();stats.recommitFailures=recommitFailures.load();
    stats.stolenBlocks=stolenBlocks.load();stats.stolenSpace=stolenSpace.load();stats.piecedChunks=piecedChunks.load();
    stats.reserveBytes=reserveBytes.load();stats.reserveReused=reserveReused.load()*PageSize;stats.reserveKept=reserveKept.load()*PageSize;
    stats.kernelPages=kernelPages.load()*PageSize;
    // The four classes with the most bytes on their free lists.
    for(unsigned c=0;c<Classes;++c) {
        size_t bytes=classFree[c].load(std::memory_order_relaxed);
        for(unsigned k=0;k<4;++k) {
            if(bytes>stats.freeClassBytes[k]) {
                for(unsigned m=3;m>k;--m){stats.freeClassBytes[m]=stats.freeClassBytes[m-1];stats.freeClassSize[m]=stats.freeClassSize[m-1];}
                stats.freeClassBytes[k]=bytes;stats.freeClassSize[k]=classSize(c);break;
            }
        }
    }
    for(unsigned c=0;c<Classes;++c) {
        size_t bytes=classLive[c].load(std::memory_order_relaxed);
        for(unsigned k=0;k<4;++k) {
            if(bytes>stats.liveClassBytes[k]) {
                for(unsigned m=3;m>k;--m){stats.liveClassBytes[m]=stats.liveClassBytes[m-1];stats.liveClassSize[m]=stats.liveClassSize[m-1];}
                stats.liveClassBytes[k]=bytes;stats.liveClassSize[k]=classSize(c);break;
            }
        }
    }
    return stats;
}
}

// Every C++ allocation of the host goes through heapAlloc: the replaceable
// forms of <new>, all of them, so none of libc++'s own is linked.
namespace {
void* get(size_t size,size_t alignment) {
    void* block=azimuth::heapAlloc(size?size:1,alignment,false);
    if(!block)throw std::bad_alloc();
    return block;
}
void* getNothrow(size_t size,size_t alignment) noexcept {return azimuth::heapAlloc(size?size:1,alignment,false);}
}
void* operator new(size_t size){return get(size,16);}
void* operator new[](size_t size){return get(size,16);}
void* operator new(size_t size,const std::nothrow_t&) noexcept{return getNothrow(size,16);}
void* operator new[](size_t size,const std::nothrow_t&) noexcept{return getNothrow(size,16);}
void* operator new(size_t size,std::align_val_t alignment){return get(size,size_t(alignment));}
void* operator new[](size_t size,std::align_val_t alignment){return get(size,size_t(alignment));}
void* operator new(size_t size,std::align_val_t alignment,const std::nothrow_t&) noexcept{return getNothrow(size,size_t(alignment));}
void* operator new[](size_t size,std::align_val_t alignment,const std::nothrow_t&) noexcept{return getNothrow(size,size_t(alignment));}
void operator delete(void* block) noexcept{azimuth::heapFree(block);}
void operator delete[](void* block) noexcept{azimuth::heapFree(block);}
void operator delete(void* block,size_t) noexcept{azimuth::heapFree(block);}
void operator delete[](void* block,size_t) noexcept{azimuth::heapFree(block);}
void operator delete(void* block,const std::nothrow_t&) noexcept{azimuth::heapFree(block);}
void operator delete[](void* block,const std::nothrow_t&) noexcept{azimuth::heapFree(block);}
void operator delete(void* block,std::align_val_t) noexcept{azimuth::heapFree(block);}
void operator delete[](void* block,std::align_val_t) noexcept{azimuth::heapFree(block);}
void operator delete(void* block,size_t,std::align_val_t) noexcept{azimuth::heapFree(block);}
void operator delete[](void* block,size_t,std::align_val_t) noexcept{azimuth::heapFree(block);}
void operator delete(void* block,std::align_val_t,const std::nothrow_t&) noexcept{azimuth::heapFree(block);}
void operator delete[](void* block,std::align_val_t,const std::nothrow_t&) noexcept{azimuth::heapFree(block);}
