#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "platform/memory.hpp"

// Every arena the port carves gets this many times the quadwords retail asked
// for: the game sizes many allocations with the host's sizeof, which grows
// with 8-byte pointers.
#ifdef __vita__
// The PS Vita is 32-bit like the PS2, so the game's structures keep their retail sizes.
// The PS Vita is short of memory: one and a half times retail, the port's additions fit in the half.
constexpr int kArenaHeadroom = 3;
constexpr int kArenaHeadroomDivisor = 2;
#else
constexpr int kArenaHeadroom = 4;
constexpr int kArenaHeadroomDivisor = 1;
#endif

// quads scaled by the headroom.
constexpr int ArenaScale(int quads) {
    return static_cast<int>(static_cast<long long>(quads) * kArenaHeadroom / kArenaHeadroomDivisor);
}

// A zeroed, 64-byte aligned block of at least `bytes`, with `lead` usable
// bytes before it, kept for `owner` and handed back to it while it fits. An
// unmapped page follows it so a run past the end faults at once. A debug build
// stops if no block lies above 4 GiB, so a mapping that drifted low cannot hide
// a pointer the game truncates.
unsigned char *ArenaBlock(const void *owner, std::size_t bytes, std::size_t lead = 0);

// Zeroes every block, as retail's clear of the whole GlobalDataBuffer does.
void ArenaClearAll();

// Retired blocks count: the game can still hold a pointer into one.
bool ArenaContains(const void *pointer);

// Takes the bases rather than reading the blocks, so tests drive the check ArenaBlock runs.
void ArenaRequireOneAbove4GiB(const void *const *bases, std::size_t count);

[[noreturn]] void ArenaOverflow(const void *arena, int used, int limit);

// A name tells the log which carve ran dry. A char * binds here, not to the pointer overload,
// so cast arena addresses to const void * before passing them.
[[noreturn]] void ArenaOverflow(const char *name, int used, int limit);

// The image is far smaller than 2 GiB, so of the addresses that end in the 32 bits the game kept,
// the one nearest an address inside the image is the one that was truncated. Exact wherever the
// image sits.
inline std::uintptr_t WidenNear(std::uintptr_t anchor, std::uint32_t low) {
    if constexpr (sizeof(std::uintptr_t) == 4) {
        // 32-bit hosts (the PS Vita): an address is its low 32 bits, as on the PS2. Nothing was lost.
        (void)anchor;
        return low;
    }
    constexpr std::uintptr_t kWindow = static_cast<std::uintptr_t>(std::uint64_t{1} << (sizeof(std::uintptr_t) == 4 ? 0 : 32));
    std::uintptr_t           candidate = (anchor & ~(kWindow - 1)) | low;
    if (candidate > anchor && candidate - anchor > kWindow / 2 && candidate >= kWindow) {
        candidate -= kWindow;
    } else if (candidate < anchor && anchor - candidate > kWindow / 2) {
        candidate += kWindow;
    }
    return candidate;
}

// A pointer into the executable's image (a global, a static, a literal) back from the int the game
// stored it in; null for 0.
void *PortImagePointer(std::int32_t truncated);

namespace kz::arena {

/**
 *
 * Identifies one active root mapping and its explicitly requested writable extent.
 *
 */
struct Region {
    const void              *root = nullptr; /**< Canonical root address returned by ArenaBlock. */
    std::span<unsigned char> writable;       /**< Writable bytes including the requested lead space. */
    std::uint64_t            generation = 0; /**< Mapping identity renewed when its contents are cleared, retired, or its requested extent grows. */
};

/**
 *
 * Returns an active root's actual writable extent without accepting guards or retired mappings.
 *
 */
std::optional<Region> RegionFor(const void *pointer);

/**
 *
 * Checks that a captured root mapping still owns the same contents and writable bytes.
 *
 */
bool IsLive(const Region &region);

/**
 *
 * Returns a value that changes whenever any mapping's identity changes, so IsLive results can be cached.
 *
 */
std::uint64_t Epoch();

} // namespace kz::arena
