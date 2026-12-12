// Diagnostics for the Vita, from DCVita (github.com/DCViber/DCVita, port-vita/src/host/diag.cpp). Everything goes to
// stderr, which VitaMain sends to KZ_VITA_ROOT/log.txt.
//
// - Hang dump: holding L + R + SELECT for 3 seconds crashes the game on purpose, so the Vita saves a core dump
//   (ux0:data/psp2core-*.psp2dmp) recording where every thread was. For a game stuck with nothing on screen; read it
//   with vita-parse-core and the build's ELF.
// - Backtraces: abort and every C++ exception (the first 32) log the return addresses up the stack, with an anchor
//   address so they can be matched to the ELF with addr2line (the Vita loads the game where it chooses). Both are
//   link-time wraps (-Wl,--wrap=abort,--wrap=__cxa_throw, cmake/KazarovVita.cmake).
// - exit: the game's log is written out (KzVitaBeforeExit, if the game defines it), then the process ends at once.
//   Running the C library's exit handlers with the logger's thread still alive crashed that thread in libpthread's
//   clean-up, which lost the log of the failure that caused the exit.

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include <atomic>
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
