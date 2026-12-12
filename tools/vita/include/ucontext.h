// What Kazarov's eekernel threads (sce/eekernel_threads.cpp) use of POSIX ucontext, which VitaSDK's newlib
// does not have: a context made on a stack of its own with makecontext and entered with swapcontext.
// The threads are cooperative and switch only through swapcontext, a call, so a context holds the
// registers the AAPCS has a callee preserve (r4 to r11, sp, lr, d8 to d15) and no signal mask.
#pragma once

#include <cstddef>
#include <cstdint>

/**
 * The callee-saved 32-bit ARM registers used by Kazarov's cooperative host threads.
 * The field order is shared with the register offsets in ucontext.cpp.
 */
struct ucontext_t {
    std::uint32_t r[8] = {}; /**< r4 to r11. */
    std::uint32_t sp = 0;    /**< Stack pointer. */
    std::uint32_t lr = 0;    /**< Where the context resumes. */
    std::uint64_t d[8] = {}; /**< d8 to d15. */

    struct {
        void       *ss_sp = nullptr; /**< Stack memory. */
        int         ss_flags = 0;    /**< Stack flags. */
        std::size_t ss_size = 0;     /**< Stack size in bytes. */
    } uc_stack;                      /**< Stack used to prepare this context. */

    ucontext_t *uc_link = nullptr; /**< Context entered when this context returns. */
};

/** Initializes a context for makecontext without capturing the current registers. */
int getcontext(ucontext_t *ucp);

/** Prepares ucp to call func on its configured stack and enter uc_link when func returns. */
void makecontext(ucontext_t *ucp, void (*func)(), int argc, ...);

/** Saves the calling context into from and enters to. Returns zero when a later switch resumes from. */
extern "C" int swapcontext(ucontext_t *from, const ucontext_t *to);
