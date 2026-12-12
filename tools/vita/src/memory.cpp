// The arenas' memory on the PS Vita (platform/memory.hpp), in place of Kazarov's mmap one. From sycorange's
// Chronicle Vita port (port/vita/src/memory.cpp).
//
// Userland on the Vita cannot change page permissions, so the page after each arena is reserved but
// not protected: an overrun is caught by the arena's own bounds checks, not a fault. Every arena's size
// is added to a running total (KzVitaArenaBytes) so the log shows how much of the Vita's memory they take.

#include "platform/memory.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "vita_memory.hpp"

namespace {

constexpr kz::size_t kPage = 0x1000;

kz::size_t g_arena_bytes = 0;

kz::size_t RoundUp(kz::size_t value, kz::size_t to) { return (value + to - 1) / to * to; }

} // namespace

kz::size_t KzVitaArenaBytes() { return g_arena_bytes; }

kz::size_t ArenaMemoryPageSize() { return kPage; }

ArenaMemory ArenaMemoryMap(kz::size_t bytes, kz::size_t lead) {
    kz::size_t capacity = RoundUp(bytes == 0 ? 64 : bytes, 64);
    kz::size_t map_size = RoundUp(lead + capacity, kPage) + kPage;
    auto      *map = static_cast<unsigned char *>(aligned_alloc(kPage, map_size));
    if (map == nullptr) {
        // newlib's printf on the Vita has no %zu.
        std::fprintf(stderr, "arena: cannot allocate %lu bytes (%lu already in arenas)\n",
                     static_cast<unsigned long>(map_size), static_cast<unsigned long>(g_arena_bytes));
        std::abort();
    }
    std::memset(map, 0, map_size);
    g_arena_bytes += map_size;
    std::fprintf(stderr, "arena: %lu bytes (%lu in arenas)\n", static_cast<unsigned long>(map_size),
                 static_cast<unsigned long>(g_arena_bytes));
    return {map, map_size, map + map_size - kPage - capacity, capacity, lead};
}

void ArenaMemoryZero(const ArenaMemory &memory) { ArenaMemoryZeroByRemap(memory); }

void ArenaMemoryZeroByRemap(const ArenaMemory &memory) { std::memset(memory.map, 0, memory.map_size - kPage); }

const unsigned char *ArenaMemoryGuard(const ArenaMemory &memory) { return memory.base + memory.capacity; }

void ArenaMemoryUnmap(ArenaMemory &memory) {
    if (memory.map != nullptr) {
        g_arena_bytes -= memory.map_size;
        std::free(memory.map);
    }
    memory = {};
}
