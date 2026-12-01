// The engine's memory: an arena over the block the firmware lends
// (viper_memory_scratch(), the emulators' ROM buffer: 2 MB on a device),
// with the heap behind it.
//
// Duke's big tables (wall[], sprite[], hittype[], script[], ..., game/
// duke_tables.c), its startup allocations (palette lookups, tiles[], the
// translucency table) and its tile cache all come from here: the app's own
// image takes most of the PSRAM the system has free, so they can't come from
// the heap. The arena is first fit over a free list kept in the blocks'
// headers, as Doom's zone is (../../doom/main/doom_memory.cpp). When it's
// full, a block comes from the heap, while more than kHeapReserve stays free
// for the rest of the system. Every block is in the arena or on a list, so
// duke_memory_shutdown() frees them all, wherever the engine was.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include "duke_platform.h"
#include "viper_app.h"

namespace {

constexpr size_t kAlign = 16;
constexpr size_t kUsedBit = 1;

struct Block {
    size_t size;      // whole block, header included; kUsedBit when in use
    size_t prev_size; // the block before's size, 0 for the first
    Block *free_prev; // in the free list, while free
    Block *free_next;
};
constexpr size_t kHeader = (sizeof(Block) + kAlign - 1) & ~(kAlign - 1);
constexpr size_t kMinBlock = kHeader + kAlign;

// What PSRAM the engine leaves the rest of the system when it takes heap
// blocks (the SD card's buffers, LVGL, the system's own allocations)
constexpr uint32_t kHeapReserve = 256 * 1024;
// The arena when the firmware has no block to lend: the biggest of these that
// malloc() gives
constexpr size_t kOwnArenaSizes[] = {3u << 20, 2u << 20, 1536u << 10, 1u << 20};
// What the tile cache leaves free in the arena, for what the engine allocates
// after it (a level's allocations, the sound's buffers)
constexpr size_t kCacheHeadroom = 192 * 1024;
// The tile cache can come from the heap instead, when that gives it more: as
// much as leaves the system this much PSRAM (the heap's reserve, and what it
// allocates while the game plays: the SD card's buffers, the screen), up to
// kCacheHeapMost. More than the art in view at once stops the cache
// rereading tiles from the SD card in the middle of a level (DESIGN.md's
// phase 5)
constexpr uint32_t kCacheHeapLeave = 512 * 1024;
constexpr size_t kCacheHeapMost = 1536 * 1024;

struct Arena {
    void *raw = nullptr; // what malloc() gave, for an arena of our own
    uint8_t *base = nullptr;
    size_t size = 0;
    bool borrowed = false; // the firmware's, not freed
    Block *free_head = nullptr;
    size_t used = 0;
    size_t peak = 0;
};
Arena s_arena;

// Blocks from the heap: a header in front of each keeps them in a list
struct HeapHdr {
    HeapHdr *prev;
    HeapHdr *next;
    size_t size;
    size_t pad_;
};
static_assert(sizeof(HeapHdr) % kAlign == 0, "heap header keeps alignment");
HeapHdr s_heap_list; // linked to itself by duke_memory_init()
size_t s_heap_used = 0;
size_t s_heap_peak = 0;

inline size_t block_size(const Block *b) { return b->size & ~kUsedBit; }
inline bool block_used(const Block *b) { return b->size & kUsedBit; }
inline uint8_t *arena_end() { return s_arena.base + s_arena.size; }
inline Block *next_block(Block *b) {
    uint8_t *n = reinterpret_cast<uint8_t *>(b) + block_size(b);
    return n < arena_end() ? reinterpret_cast<Block *>(n) : nullptr;
}
inline Block *prev_block(Block *b) {
    return b->prev_size ? reinterpret_cast<Block *>(reinterpret_cast<uint8_t *>(b) - b->prev_size)
                        : nullptr;
}

void free_list_push(Block *b) {
    b->free_prev = nullptr;
    b->free_next = s_arena.free_head;
    if (s_arena.free_head) {
        s_arena.free_head->free_prev = b;
    }
    s_arena.free_head = b;
}

void free_list_remove(Block *b) {
    if (b->free_prev) {
        b->free_prev->free_next = b->free_next;
    } else {
        s_arena.free_head = b->free_next;
    }
    if (b->free_next) {
        b->free_next->free_prev = b->free_prev;
    }
}

void arena_setup(void *mem, size_t size, bool borrowed) {
    const uintptr_t start =
        (reinterpret_cast<uintptr_t>(mem) + kAlign - 1) & ~(uintptr_t)(kAlign - 1);
    size -= start - reinterpret_cast<uintptr_t>(mem);
    size &= ~(kAlign - 1);
    s_arena.raw = mem;
    s_arena.base = reinterpret_cast<uint8_t *>(start);
    s_arena.size = size;
    s_arena.borrowed = borrowed;
    s_arena.free_head = nullptr;
    s_arena.used = 0;
    s_arena.peak = 0;
    Block *b = reinterpret_cast<Block *>(s_arena.base);
    b->size = size;
    b->prev_size = 0;
    free_list_push(b);
}

void *arena_alloc(size_t size) {
    const size_t need = std::max(kMinBlock, (kHeader + size + kAlign - 1) & ~(kAlign - 1));
    for (Block *b = s_arena.free_head; b; b = b->free_next) {
        const size_t have = block_size(b);
        if (have < need) {
            continue;
        }
        free_list_remove(b);
        if (have - need >= kMinBlock) {
            // Split: the rest stays free
            Block *rest = reinterpret_cast<Block *>(reinterpret_cast<uint8_t *>(b) + need);
            rest->size = have - need;
            rest->prev_size = need;
            if (Block *after = next_block(rest)) {
                after->prev_size = rest->size;
            }
            free_list_push(rest);
            b->size = need;
        }
        b->size |= kUsedBit;
        s_arena.used += block_size(b);
        s_arena.peak = std::max(s_arena.peak, s_arena.used);
        return reinterpret_cast<uint8_t *>(b) + kHeader;
    }
    return nullptr;
}

void arena_free(void *ptr) {
    Block *b = reinterpret_cast<Block *>(static_cast<uint8_t *>(ptr) - kHeader);
    b->size &= ~kUsedBit;
    s_arena.used -= b->size;
    // Join the free neighbours
    if (Block *n = next_block(b); n && !block_used(n)) {
        free_list_remove(n);
        b->size += n->size;
    }
    if (Block *p = prev_block(b); p && !block_used(p)) {
        free_list_remove(p);
        p->size += b->size;
        b = p;
    }
    if (Block *n = next_block(b)) {
        n->prev_size = b->size;
    }
    free_list_push(b);
}

inline bool in_arena(const void *ptr) {
    const uint8_t *p = static_cast<const uint8_t *>(ptr);
    return s_arena.base && p >= s_arena.base && p < arena_end();
}

void *heap_alloc(size_t size) {
    uint32_t free_bytes = 0;
    if (viper_memory(VIPER_MEMORY_PSRAM, &free_bytes, nullptr)) {
        if (free_bytes < size + sizeof(HeapHdr) + kHeapReserve) {
            return nullptr;
        }
    }
    auto *h = static_cast<HeapHdr *>(malloc(sizeof(HeapHdr) + size));
    if (!h) {
        return nullptr;
    }
    h->size = size;
    h->prev = &s_heap_list;
    h->next = s_heap_list.next;
    s_heap_list.next->prev = h;
    s_heap_list.next = h;
    s_heap_used += size;
    s_heap_peak = std::max(s_heap_peak, s_heap_used);
    return h + 1;
}

void heap_free(void *ptr) {
    HeapHdr *h = static_cast<HeapHdr *>(ptr) - 1;
    h->prev->next = h->next;
    h->next->prev = h->prev;
    s_heap_used -= h->size;
    free(h);
}

// What a block holds, for realloc()
size_t capacity(void *ptr) {
    if (in_arena(ptr)) {
        return block_size(reinterpret_cast<Block *>(static_cast<uint8_t *>(ptr) - kHeader)) -
               kHeader;
    }
    return (static_cast<HeapHdr *>(ptr) - 1)->size;
}

} // namespace

extern "C" {

int duke_memory_init(void) {
    s_heap_list.prev = s_heap_list.next = &s_heap_list;
    s_heap_used = s_heap_peak = 0;
#ifdef VIPER_APP_STATIC_NAME
    // The simulator: a 64-bit host's tables (pointers in them) take some
    // 200 KB more of the arena than a device's, which would leave the tile
    // cache less than a device has (214 KB, too little once a level's sounds
    // are cached too). So an arena of its own, that much bigger than the
    // 2 MB a device borrows: the cache comes out as a device's (375 KB).
    constexpr size_t kSimArena = (2u << 20) + 200 * 1024;
    if (void *mem = malloc(kSimArena)) {
        arena_setup(mem, kSimArena, false);
        return 1;
    }
#endif
    size_t size = 0;
    if (void *lent = viper_memory_scratch(&size); lent && size >= (1u << 20)) {
        arena_setup(lent, size, true);
        return 1;
    }
    for (size_t try_size : kOwnArenaSizes) {
        if (void *mem = malloc(try_size)) {
            arena_setup(mem, try_size, false);
            return 1;
        }
    }
    return 0;
}

void duke_memory_shutdown(void) {
    if (s_heap_list.next) {
        while (s_heap_list.next != &s_heap_list) {
            heap_free(s_heap_list.next + 1);
        }
    }
    if (s_arena.raw && !s_arena.borrowed) {
        free(s_arena.raw);
    }
    s_arena = Arena{};
    s_heap_used = s_heap_peak = 0;
}

void *duke_malloc(size_t size) {
    if (void *p = arena_alloc(size)) {
        return p;
    }
    return heap_alloc(size);
}

void duke_free(void *ptr) {
    if (!ptr) {
        return;
    }
    if (in_arena(ptr)) {
        arena_free(ptr);
    } else {
        heap_free(ptr);
    }
}

void *duke_calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        return nullptr;
    }
    void *p = duke_malloc(count * size);
    if (p) {
        memset(p, 0, count * size);
    }
    return p;
}

void *duke_realloc(void *ptr, size_t size) {
    if (!ptr) {
        return duke_malloc(size);
    }
    if (size == 0) {
        duke_free(ptr);
        return nullptr;
    }
    void *p = duke_malloc(size);
    if (p) {
        memcpy(p, ptr, std::min(capacity(ptr), size));
        duke_free(ptr);
    }
    return p;
}

void *duke_memory_cache_alloc(size_t *size, size_t most) {
    // The arena's largest block, less what the engine allocates after
    size_t arena = duke_memory_cache_size();
    // Or a heap block, which leaves the system kCacheHeapLeave
    size_t heap = 0;
    uint32_t free_bytes = 0;
    if (viper_memory(VIPER_MEMORY_PSRAM, &free_bytes, nullptr) &&
        free_bytes > kCacheHeapLeave + kHeapReserve) {
        heap = std::min<size_t>(free_bytes - kCacheHeapLeave, kCacheHeapMost);
    }
    heap = std::min(heap, most);
    arena = std::min(arena, most);
    if (heap > arena) {
        // (free bytes aren't one block: smaller until one fits)
        for (size_t try_size = heap & ~size_t(0xffff); try_size > arena; try_size -= 0x10000) {
            if (void *p = heap_alloc(try_size)) {
                *size = try_size;
                return p;
            }
        }
    }
    for (size_t try_size = arena; try_size >= 0x10000; try_size -= 0x10000) {
        if (void *p = arena_alloc(try_size)) {
            *size = try_size;
            return p;
        }
    }
    *size = 0;
    return nullptr;
}

size_t duke_memory_cache_size(void) {
    size_t largest = 0;
    for (Block *b = s_arena.free_head; b; b = b->free_next) {
        largest = std::max(largest, block_size(b));
    }
    const size_t reserve = kCacheHeadroom + kHeader;
    return largest > reserve ? largest - reserve : 0;
}

size_t duke_heap_used(void) { return s_arena.used + s_heap_used; }

size_t duke_heap_peak(void) { return s_arena.peak + s_heap_peak; }

void duke_memory_stats(duke_memory_stats_t *stats) {
    stats->arena_size = s_arena.size;
    stats->arena_used = s_arena.used;
    stats->arena_peak = s_arena.peak;
    stats->heap_used = s_heap_used;
    stats->heap_peak = s_heap_peak;
    stats->arena_borrowed = s_arena.borrowed ? 1 : 0;
}

} // extern "C"
