// ucontext.h's three calls on the Vita's 32-bit ARM: the context switch is a call, so only the registers
// the AAPCS has a callee preserve are saved and loaded. The offsets follow ucontext_t: r4-r11 at 0, sp at 32,
// lr at 36, d8-d15 at 40.

#include <ucontext.h>

#include <cstdio>
#include <cstdlib>

static_assert(offsetof(ucontext_t, sp) == 32 && offsetof(ucontext_t, lr) == 36 && offsetof(ucontext_t, d) == 40);

extern "C" void kz_vita_context_start();

// from in r0, to in r1.
asm(R"(
    .text
    .syntax unified
    .arm
    .global swapcontext
    .type swapcontext, %function
    .p2align 2
swapcontext:
    stmia r0, {r4-r11}
    str sp, [r0, #32]
    str lr, [r0, #36]
    add r2, r0, #40
    vstmia r2, {d8-d15}

    ldmia r1, {r4-r11}
    ldr sp, [r1, #32]
    ldr lr, [r1, #36]
    add r2, r1, #40
    vldmia r2, {d8-d15}
    mov r0, #0
    bx lr
    .size swapcontext, . - swapcontext

    @ A made context's first entry: r4 is its function, r5 the context.
    .global kz_vita_context_start
    .type kz_vita_context_start, %function
    .p2align 2
kz_vita_context_start:
    blx r4
    mov r0, r5
    bl kz_vita_context_finished
    udf #0
    .size kz_vita_context_start, . - kz_vita_context_start
)");

extern "C" [[noreturn]] void kz_vita_context_finished(ucontext_t *ucp) {
    if (ucp->uc_link != nullptr) {
        ucontext_t done;
        swapcontext(&done, ucp->uc_link);
    }
    std::fprintf(stderr, "ucontext: a context's function returned with no uc_link\n");
    std::abort();
}

int getcontext(ucontext_t *ucp) {
    *ucp = {};
    return 0;
}

void makecontext(ucontext_t *ucp, void (*func)(), int, ...) {
    auto top = reinterpret_cast<std::uintptr_t>(ucp->uc_stack.ss_sp) + ucp->uc_stack.ss_size;
    ucp->sp = static_cast<std::uint32_t>(top & ~std::uintptr_t{7}); // the AAPCS keeps sp 8-byte aligned at calls
    ucp->r[0] = reinterpret_cast<std::uint32_t>(func);              // r4
    ucp->r[1] = reinterpret_cast<std::uint32_t>(ucp);               // r5
    ucp->r[7] = 0;                                                   // r11: the frame chain ends here
    ucp->lr = reinterpret_cast<std::uint32_t>(&kz_vita_context_start);
}
