#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif

#ifdef KZ_PORT_TRACY
#include <tracy/Tracy.hpp>

#include <memory>
#endif

namespace gfx::profile {

// Set by the host each frame; zones and plots record only while it is true and a profiler is connected.
inline std::atomic<bool> enabled{false};

inline bool Enabled() { return enabled.load(std::memory_order_relaxed); }

inline void SetEnabled(bool value) { enabled.store(value, std::memory_order_relaxed); }

} // namespace gfx::profile

// Per-site inclusive timings for builds without Tracy; a host turns `sampling` on and reads `sites`.
namespace gfx::profile {

/**
 * One instrumented site's inclusive time, kept apart for the game thread and every other thread.
 */
struct Site {
    const char                *name = nullptr; /**< The zone's label. */
    std::atomic<std::uint64_t> game_ns{0};     /**< Nanoseconds spent on the game thread. */
    std::atomic<std::uint64_t> game_count{0};  /**< Entries on the game thread. */
    std::atomic<std::uint64_t> other_ns{0};    /**< Nanoseconds spent on other threads. */
    std::atomic<std::uint64_t> other_count{0}; /**< Entries on other threads. */
    std::atomic<std::uint64_t> game_self_ns{0}; /**< Game-thread time less that of zones opened inside it. */
    std::atomic<std::uint64_t> game_children{0}; /**< Zones opened directly inside it on the game thread. */
    bool                       fine = false;      /**< Entered many times a frame: timed only while sampling_fine. */
};

inline constexpr int               kMaxSites = 512;
inline std::array<Site, kMaxSites> sites;               /**< Registered sites, in registration order. */
inline std::atomic<int>            site_count{0};       /**< Number of registered sites. */
inline std::atomic<bool>           sampling{false};     /**< Whether zones currently record time. */
// Whether fine zones record too. A clock read can cost microseconds (about 14 us a zone on the Vita), so
// thousands of fine zones a frame would mostly time themselves.
inline std::atomic<bool>           sampling_fine{false};
inline thread_local bool           game_thread = false; /**< Whether this thread runs the game loop. */
class Zone;
inline thread_local Zone          *open_zone = nullptr; /**< The innermost recording zone on this thread. */

/**
 * Registers a zone site on its first entry; sites past the table's end share its last slot.
 */
inline Site &RegisterSite(const char *name) {
    const int index = site_count.fetch_add(1, std::memory_order_relaxed);
    Site     &site = sites[static_cast<std::size_t>(index < kMaxSites ? index : kMaxSites - 1)];
    site.name = index < kMaxSites ? name : "(overflow)";
    return site;
}

/**
 * The zones' clock in nanoseconds. On the Vita steady_clock goes through clock_gettime and a software 64-bit
 * division (several microseconds a read); the kernel's microsecond process clock is read directly instead.
 */
inline std::uint64_t ZoneClockNs() {
#ifdef __vita__
    return static_cast<std::uint64_t>(sceKernelGetProcessTimeWide()) * 1000u;
#else
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

/**
 * Adds the time between its construction and destruction to a site while sampling.
 */
class Zone {
public:
    explicit Zone(Site &site)
        : site_(sampling.load(std::memory_order_relaxed) &&
                        (!site.fine || sampling_fine.load(std::memory_order_relaxed))
                    ? &site
                    : nullptr) {
        if (site_ != nullptr) {
            parent_ = open_zone;
            open_zone = this;
            start_ = ZoneClockNs();
        }
    }

    Zone(const Zone &) = delete;
    Zone &operator=(const Zone &) = delete;

    ~Zone() {
        if (site_ == nullptr) {
            return;
        }
        const std::uint64_t ns = ZoneClockNs() - start_;
        open_zone = parent_;
        if (game_thread) {
            site_->game_ns.fetch_add(ns, std::memory_order_relaxed);
            site_->game_count.fetch_add(1, std::memory_order_relaxed);
            site_->game_self_ns.fetch_add(ns > child_ns_ ? ns - child_ns_ : 0, std::memory_order_relaxed);
            site_->game_children.fetch_add(children_, std::memory_order_relaxed);
            if (parent_ != nullptr) {
                parent_->child_ns_ += ns;
                ++parent_->children_;
            }
        } else {
            site_->other_ns.fetch_add(ns, std::memory_order_relaxed);
            site_->other_count.fetch_add(1, std::memory_order_relaxed);
        }
    }

private:
    Site                                 *site_;
    Zone                                 *parent_ = nullptr;
    std::uint64_t                         child_ns_ = 0;
    std::uint32_t                         children_ = 0;
    std::uint64_t                         start_ = 0;
};

} // namespace gfx::profile

#define KZ_PROFILE_CONCAT_INNER(a, b) a##b
#define KZ_PROFILE_CONCAT(a, b) KZ_PROFILE_CONCAT_INNER(a, b)
#define KZ_PROFILE_SITE_ZONE(variable, name)                                                                         \
    static ::gfx::profile::Site &KZ_PROFILE_CONCAT(variable##_site_, __LINE__) = ::gfx::profile::RegisterSite(name); \
    const ::gfx::profile::Zone   variable(KZ_PROFILE_CONCAT(variable##_site_, __LINE__))
namespace gfx::profile {
/** Registers a fine site (see Site::fine). */
inline Site &RegisterFineSite(const char *name) {
    Site &site = RegisterSite(name);
    site.fine = true;
    return site;
}
} // namespace gfx::profile
#define KZ_PROFILE_SITE_FINE_ZONE(variable, name)                                                                        \
    static ::gfx::profile::Site &KZ_PROFILE_CONCAT(variable##_site_, __LINE__) = ::gfx::profile::RegisterFineSite(name); \
    const ::gfx::profile::Zone   variable(KZ_PROFILE_CONCAT(variable##_site_, __LINE__))

#ifdef KZ_PORT_TRACY
#define KZ_PROFILE_ZONE(name) ZoneNamedN(kz_profile_zone, name, ::gfx::profile::Enabled())
#define KZ_PROFILE_THREAD(name) tracy::SetThreadName(name)
#define KZ_PROFILE_PLOT(name, value)                      \
    do {                                                  \
        if (::gfx::profile::Enabled())                    \
            TracyPlot(name, static_cast<int64_t>(value)); \
    } while (false)
// GPU zones reference the renderer context, so only renderer sources that include gfx/context.hpp may use them.
#define KZ_PROFILE_GPU_ZONE(cmd, name)                                  \
    TracyVkNamedZone(::gfx::detail::g.tracy_vk, kz_gpu_zone, cmd, name, \
                     ::gfx::profile::Enabled() && ::gfx::detail::g.tracy_vk != nullptr)
#define KZ_PROFILE_GPU_BEGIN(slot, cmd, name)                                                                                         \
    do {                                                                                                                              \
        static constexpr tracy::SourceLocationData kz_gpu_srcloc{name, TracyFunction, TracyFile,                                      \
                                                                 static_cast<uint32_t>(TracyLine), 0};                                \
        const bool                                 kz_gpu_active = ::gfx::profile::Enabled() && ::gfx::detail::g.tracy_vk != nullptr; \
        ::gfx::detail::g.slot.reset();                                                                                                \
        if (kz_gpu_active)                                                                                                            \
            ::gfx::detail::g.slot = std::make_unique<tracy::VkCtxScope>(::gfx::detail::g.tracy_vk,                                    \
                                                                        &kz_gpu_srcloc, cmd, true);                                   \
    } while (false)
#define KZ_PROFILE_GPU_END(slot) ::gfx::detail::g.slot.reset()
#else
#define KZ_PROFILE_ZONE(name) KZ_PROFILE_SITE_ZONE(kz_profile_zone, name)
#define KZ_PROFILE_THREAD(name)
#define KZ_PROFILE_PLOT(name, value) \
    do {                             \
    } while (false)
#define KZ_PROFILE_GPU_ZONE(cmd, name)
#define KZ_PROFILE_GPU_BEGIN(slot, cmd, name) \
    do {                                      \
    } while (false)
#define KZ_PROFILE_GPU_END(slot) \
    do {                         \
    } while (false)
#endif
