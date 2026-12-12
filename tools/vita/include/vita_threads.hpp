#pragma once

#include <cstdint>
#include <span>

namespace kz::vita_platform {

/** Returns the kernel ID of the calling thread. */
std::uint32_t CurrentThreadId();

/** Restricts the calling thread to the requested CPU cores (0 to 3; the Vita's applications get 0 to 2). */
bool SetCpuAffinity(std::span<const std::uint16_t> cpu_ids);

} // namespace kz::vita_platform
