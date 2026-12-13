// Diagnostics for the Vita, from DCVita (github.com/DCViber/DCVita, port-vita/src/host/diag.cpp). Everything goes to
// stderr, which VitaMain sends to KZ_VITA_ROOT/log.txt.
//
// - Hang dump: holding L + R + SELECT for 3 seconds crashes the game on purpose, so the Vita saves a core dump
//   (ux0:data/psp2core-*.psp2dmp) recording where every thread was. For a game stuck with nothing on screen; read it
//   with vita-parse-core and the build's ELF.
// - Backtraces: abort and every C++ exception (the first 32) log the return addresses up the stack, with an anchor
//   address so they can be matched to the ELF with addr2line (the Vita loads the game where it chooses). Both are
//   link-time wraps (-Wl,--wrap=abort,--wrap=__cxa_throw, cmake/KazarovVita.cmake).
// - Heap watch (KZ_VITA_MEMLOG=2): every live heap block of 256 KB or more, with where it was allocated, so the
//   memory log can list what holds the memory (link-time wraps of malloc, calloc, realloc, memalign and free).
// - exit: the game's log is written out (KzVitaBeforeExit, if the game defines it), then the process ends at once.
//   Running the C library's exit handlers with the logger's thread still alive crashed that thread in libpthread's
//   clean-up, which lost the log of the failure that caused the exit.

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include <atomic>
#include <cstddef>
#include <cstring>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <system_error>
#include <typeinfo>

namespace {

constexpr unsigned kHangDumpButtons = SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_SELECT;

int HangDumpThread(SceSize, void *) {
    int held = 0; // quarter-seconds the combination has been held
    for (;;) {
        sceKernelDelayThread(250 * 1000);
        SceCtrlData pad{};
        if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0 && (pad.buttons & kHangDumpButtons) == kHangDumpButtons) {
            if (++held == 12) {
                std::fprintf(stderr, "vita: hang dump requested (L+R+SELECT): crashing on purpose for a core dump\n");
                std::fflush(nullptr);
                __builtin_trap();
            }
        } else {
            held = 0;
        }
    }
    return 0;
}

// VitaSDK ships libgcc's ARM unwinder but not its <unwind.h>, so the two calls are declared here under local names
// (ARM EHABI: the program counter is core register 15, read as a 32-bit value).
struct UnwindContext;
using UnwindTraceFn = int (*)(UnwindContext *, void *);
extern "C" int UnwindBacktrace(UnwindTraceFn, void *) __asm__("_Unwind_Backtrace");
extern "C" int UnwindVrsGet(UnwindContext *, int, std::uint32_t, int, void *) __asm__("_Unwind_VRS_Get");
constexpr int kUrcNoReason = 0, kUrcEndOfStack = 5, kVrsCore = 0, kVrsUint32 = 0;

struct Trace {
    std::uintptr_t pcs[24];
    int            count = 0;
};

int TraceStep(UnwindContext *context, void *argument) {
    auto *trace = static_cast<Trace *>(argument);
    if (trace->count >= 24) {
        return kUrcEndOfStack;
    }
    std::uint32_t pc = 0;
    UnwindVrsGet(context, kVrsCore, 15, kVrsUint32, &pc);
    trace->pcs[trace->count++] = pc & ~1u; // the low bit only marks Thumb code
    return kUrcNoReason;
}

} // namespace

/** Starts the hang-dump watcher (VitaMain calls it). */
void KzVitaStartDiagnostics() {
    // Low priority (a larger number is lower on the Vita), so the game is never kept waiting.
    SceUID thread = sceKernelCreateThread("kz_hang_dump", HangDumpThread, 0xA0, 0x4000, 0, 0, nullptr);
    if (thread >= 0) {
        sceKernelStartThread(thread, 0, nullptr);
    }
}

extern "C" {

void KzVitaLogBacktrace(const char *what) {
    Trace trace;
    UnwindBacktrace(TraceStep, &trace);
    std::fprintf(stderr, "[trace] %s (anchor %#lx):", what,
                 static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(&KzVitaLogBacktrace)));
    for (int i = 0; i < trace.count; i++) {
        std::fprintf(stderr, " %#lx", static_cast<unsigned long>(trace.pcs[i]));
    }
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
}

void __real___cxa_throw(void *object, std::type_info *type, void (*destroy)(void *));
[[noreturn]] void __wrap___cxa_throw(void *object, std::type_info *type, void (*destroy)(void *)) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 32) {
        char what[256];
        const char *name = type != nullptr ? type->name() : "?";
        void       *base = object;
        if (type != nullptr && *type == typeid(std::system_error)) {
            const auto *error = static_cast<const std::system_error *>(object);
            std::snprintf(what, sizeof what, "C++ exception %s (%s, code %d)", name, error->what(), error->code().value());
        } else if (type != nullptr && type->__do_catch(&typeid(std::exception), &base, 1)) {
            std::snprintf(what, sizeof what, "C++ exception %s (%s)", name, static_cast<const std::exception *>(base)->what());
        } else {
            std::snprintf(what, sizeof what, "C++ exception %s", name);
        }
        KzVitaLogBacktrace(what);
    }
    __real___cxa_throw(object, type, destroy);
    __builtin_unreachable();
}

// Heap watch. Off until KzVitaHeapWatchEnable: allocations before then go untracked. No allocation or thread-local
// storage inside the hooks (the Vita's TLS allocates), so the table is fixed and guarded by a spinlock.
} // extern "C"

namespace heapwatch {
constexpr std::size_t kThreshold = 256 * 1024;
constexpr int         kEntries = 1024;
constexpr int         kDepth = 12;

struct Block {
    void         *pointer;
    std::size_t   size;
    int           depth;
    std::uint32_t pcs[kDepth];
};

std::atomic<bool> enabled{false};
std::atomic<int>  lock{0};
Block             blocks[kEntries];
int               live = 0;
int               dropped = 0;
Block             snapshot[kEntries];

void Acquire() {
    int expected = 0;
    while (!lock.compare_exchange_weak(expected, 1, std::memory_order_acquire)) {
        expected = 0;
    }
}
void Release() { lock.store(0, std::memory_order_release); }

void Add(void *pointer, std::size_t size) {
    if (pointer == nullptr || size < kThreshold || !enabled.load(std::memory_order_relaxed)) {
        return;
    }
    Trace trace;
    UnwindBacktrace(TraceStep, &trace);
    Acquire();
    if (live < kEntries) {
        Block &block = blocks[live++];
        block.pointer = pointer;
        block.size = size;
        // The first two frames are this file's hook and wrapper.
        block.depth = trace.count > 2 ? (trace.count - 2 < kDepth ? trace.count - 2 : kDepth) : 0;
        for (int i = 0; i < block.depth; i++) {
            block.pcs[i] = trace.pcs[i + 2];
        }
    } else {
        dropped++;
    }
    Release();
}

void Remove(void *pointer) {
    if (pointer == nullptr || !enabled.load(std::memory_order_relaxed)) {
        return;
    }
    Acquire();
    for (int i = 0; i < live; i++) {
        if (blocks[i].pointer == pointer) {
            blocks[i] = blocks[--live];
            break;
        }
    }
    Release();
}
} // namespace heapwatch

extern "C" {

void *__real_malloc(std::size_t size);
void *__real_calloc(std::size_t count, std::size_t size);
void *__real_realloc(void *pointer, std::size_t size);
void *__real_memalign(std::size_t alignment, std::size_t size);
void  __real_free(void *pointer);

void *__wrap_malloc(std::size_t size) {
    void *pointer = __real_malloc(size);
    heapwatch::Add(pointer, size);
    return pointer;
}
void *__wrap_calloc(std::size_t count, std::size_t size) {
    void *pointer = __real_calloc(count, size);
    heapwatch::Add(pointer, count * size);
    return pointer;
}
void *__wrap_realloc(void *pointer, std::size_t size) {
    heapwatch::Remove(pointer);
    void *moved = __real_realloc(pointer, size);
    heapwatch::Add(moved != nullptr ? moved : (size != 0 ? pointer : nullptr), size);
    return moved;
}
void *__wrap_memalign(std::size_t alignment, std::size_t size) {
    void *pointer = __real_memalign(alignment, size);
    heapwatch::Add(pointer, size);
    return pointer;
}
void __wrap_free(void *pointer) {
    heapwatch::Remove(pointer);
    __real_free(pointer);
}

void KzVitaHeapWatchEnable() { heapwatch::enabled.store(true); }

/** Writes the live watched blocks, largest first, as [trace] lines that port/vita/tools/symbolize.sh reads. */
void KzVitaHeapWatchDump(std::FILE *out) {
    using namespace heapwatch;
    Acquire();
    const int count = live;
    const int lost = dropped;
    std::memcpy(snapshot, blocks, sizeof(Block) * static_cast<std::size_t>(count));
    Release();
    std::sort(snapshot, snapshot + count, [](const Block &a, const Block &b) { return a.size > b.size; });
    std::size_t total = 0;
    for (int i = 0; i < count; i++) {
        total += snapshot[i].size;
    }
    std::fprintf(out, "heapwatch: %d live blocks of 256 KB or more, %.1f MB in all%s\n", count, total / 1048576.0,
                 lost != 0 ? " (table full: some untracked)" : "");
    for (int i = 0; i < count && i < 60; i++) {
        std::fprintf(out, "[trace] live %.2f MB (anchor %#lx):", snapshot[i].size / 1048576.0,
                     static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(&KzVitaLogBacktrace)));
        for (int j = 0; j < snapshot[i].depth; j++) {
            std::fprintf(out, " %#lx", static_cast<unsigned long>(snapshot[i].pcs[j]));
        }
        std::fprintf(out, "\n");
    }
    std::fflush(out);
}

/** The game's hook to flush its own log before the process ends (weak: optional). */
[[gnu::weak]] void KzVitaBeforeExit();

[[noreturn]] void __wrap_exit(int status) {
    if (KzVitaBeforeExit != nullptr) {
        KzVitaBeforeExit();
    }
    std::fprintf(stderr, "vita: exit %d\n", status);
    if (status != 0) {
        KzVitaLogBacktrace("exit with failure");
    }
    std::fflush(nullptr);
    sceKernelExitProcess(status);
    __builtin_unreachable();
}

[[noreturn]] void __real_abort();
[[noreturn]] void __wrap_abort() {
    KzVitaLogBacktrace("abort");
    std::fflush(nullptr);
    __real_abort();
}

} // extern "C"
