#include "vita_threads.hpp"

#include <psp2/kernel/threadmgr.h>

namespace kz::vita_platform {

std::uint32_t CurrentThreadId() { return static_cast<std::uint32_t>(sceKernelGetThreadId()); }

bool SetCpuAffinity(std::span<const std::uint16_t> cpu_ids) {
    if (cpu_ids.empty()) {
        return true;
    }
    int mask = 0;
    for (const std::uint16_t cpu_id : cpu_ids) {
        if (cpu_id > 2) {
            return false;
        }
        mask |= SCE_KERNEL_CPU_MASK_USER_0 << cpu_id;
    }
    return sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), mask) >= 0;
}

} // namespace kz::vita_platform

// Fiber stacks inside the game thread's own stack.
//
// The PS2 threads are fibers (ucontext) on one OS thread. The Vita kernel stops a thread whose stack pointer lies
// outside the stack it gave that thread when the thread waits in the kernel (stop reason 0x10006): a contended malloc
// lock or an SDL semaphore wait on a fiber with a heap stack ended the game on the device. VitaMain therefore runs the
// game on a thread with a large stack (KzVitaRunOnGameThread) and fiber stacks are cut from its lowest part.
#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace {
constexpr std::size_t kFiberStackBytes = 1024 * 1024;
constexpr int         kFiberSlots = 6; // Dark Chronicle used 2 at once (Vita3K, first dungeon)
constexpr std::size_t kMainStackBytes = 5 * 1024 * 1024;
constexpr std::size_t kGuardBytes = 64 * 1024;

std::uintptr_t   pool_base = 0;
std::atomic<int> pool_lock{0};
bool             slot_used[kFiberSlots] = {};
int              slots_in_use = 0;
int              slots_peak = 0;

struct GameThreadStart {
    int (*run)(int, const char **);
    int          argc;
    const char **argv;
    int          result;
};

int GameThreadEntry(SceSize, void *argument) {
    auto *start = *static_cast<GameThreadStart **>(argument);
    // The stack top is just above this frame; its lowest guard below the pool is left alone.
    volatile char here = 0;
    const std::uintptr_t top = reinterpret_cast<std::uintptr_t>(&here);
    const std::uintptr_t size = kMainStackBytes + kFiberStackBytes * kFiberSlots + kGuardBytes;
    pool_base = ((top - size) + kGuardBytes + 15) & ~static_cast<std::uintptr_t>(15);
    start->result = start->run(start->argc, start->argv);
    return 0;
}
} // namespace

extern "C" int KzVitaRunOnGameThread(int (*run)(int, const char **), int argc, const char **argv) {
    GameThreadStart start{run, argc, argv, 1};
    // Room for the main stack, the fiber pool, the guard and the kernel's own use at the top.
    const SceSize stack = kMainStackBytes + kFiberStackBytes * kFiberSlots + kGuardBytes + 256 * 1024;
    SceUID thread = sceKernelCreateThread("dc2_game", GameThreadEntry, 0x10000100 /* the default user priority */, stack, 0,
                                          SCE_KERNEL_CPU_MASK_USER_0, nullptr);
    if (thread < 0) {
        std::fprintf(stderr, "vita: cannot create the game thread (0x%08x); running on the main thread\n",
                     static_cast<unsigned>(thread));
        return run(argc, argv);
    }
    GameThreadStart *pointer = &start;
    sceKernelStartThread(thread, sizeof(pointer), &pointer);
    sceKernelWaitThreadEnd(thread, nullptr, nullptr);
    sceKernelDeleteThread(thread);
    return start.result;
}

extern "C" void *KzVitaFiberStackAlloc(std::size_t bytes) {
    if (pool_base != 0 && bytes <= kFiberStackBytes) {
        int expected = 0;
        while (!pool_lock.compare_exchange_weak(expected, 1, std::memory_order_acquire)) {
            expected = 0;
        }
        for (int i = 0; i < kFiberSlots; i++) {
            if (!slot_used[i]) {
                slot_used[i] = true;
                slots_in_use++;
                const bool new_peak = slots_in_use > slots_peak;
                slots_peak = new_peak ? slots_in_use : slots_peak;
                pool_lock.store(0, std::memory_order_release);
                if (new_peak) {
                    std::fprintf(stderr, "vita: %d fiber stacks in use\n", slots_peak);
                }
                return reinterpret_cast<void *>(pool_base + kFiberStackBytes * static_cast<std::size_t>(i));
            }
        }
        pool_lock.store(0, std::memory_order_release);
    }
    std::fprintf(stderr, "vita: fiber stack from the heap (pool %s): a kernel wait on it can stop the game\n",
                 pool_base != 0 ? "full" : "not set up");
    return std::malloc(bytes);
}

extern "C" void KzVitaFiberStackFree(void *stack) {
    const auto at = reinterpret_cast<std::uintptr_t>(stack);
    if (pool_base != 0 && at >= pool_base && at < pool_base + kFiberStackBytes * kFiberSlots) {
        int expected = 0;
        while (!pool_lock.compare_exchange_weak(expected, 1, std::memory_order_acquire)) {
            expected = 0;
        }
        slot_used[(at - pool_base) / kFiberStackBytes] = false;
        slots_in_use--;
        pool_lock.store(0, std::memory_order_release);
        return;
    }
    std::free(stack);
}
