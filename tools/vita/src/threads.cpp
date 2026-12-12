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
