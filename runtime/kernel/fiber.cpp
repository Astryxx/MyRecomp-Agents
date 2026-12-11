#include "fiber.h"
#include "../log.h"

#ifdef _WIN32
#include <windows.h>

namespace
{
struct Start { void (*fn)(void*); void* arg; };
void WINAPI FiberProc(void* p)
{
    Start s = *(Start*)p;
    delete (Start*)p;
    s.fn(s.arg);
}
}   // namespace

HostFiber* Fiber_ConvertThread() { return (HostFiber*)ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH); }

HostFiber* Fiber_Create(size_t stackReserve, void (*fn)(void*), void* arg)
{
    void* f = CreateFiberEx(64 * 1024, stackReserve, FIBER_FLAG_FLOAT_SWITCH, FiberProc, new Start{ fn, arg });
    if (!f) FATAL("CreateFiberEx failed ({})", GetLastError());
    return (HostFiber*)f;
}

void Fiber_Switch(HostFiber* f) { SwitchToFiber(f); }
void Fiber_Delete(HostFiber* f) { DeleteFiber(f); }

#else
#include <sys/mman.h>
#ifndef __ANDROID__
#include <ucontext.h>
#endif
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstring>

// Android's C library has no makecontext and swapcontext. There a fiber is its stack pointer:
// Fiber_SwapStack pushes the registers that a call preserves, stores the stack pointer, loads
// the next fiber's and pops its registers.
#ifdef __ANDROID__
extern "C" void Fiber_SwapStack(void** from, void* to);
#if defined(__aarch64__)
constexpr size_t kSavedWords = 22;   // x19-x30, d8-d15, FPCR, padding
constexpr size_t kEntryWord = 11;    // x30
asm(R"(
    .text
    .p2align 4
    .globl Fiber_SwapStack
    .hidden Fiber_SwapStack
    .type Fiber_SwapStack, %function
Fiber_SwapStack:
    sub sp, sp, #176
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mrs x9, fpcr
    str x9, [sp, #160]
    mov x9, sp
    str x9, [x0]
    mov sp, x1
    ldr x9, [sp, #160]
    msr fpcr, x9
    ldp x19, x20, [sp, #0]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    add sp, sp, #176
    ret
    .size Fiber_SwapStack, . - Fiber_SwapStack
)");
#else
#error "no fiber switch for this CPU"
#endif
#endif

struct HostFiber
{
#ifdef __ANDROID__
    void* sp = nullptr;
#else
    ucontext_t ctx;
#endif
    void* stack = nullptr;
    size_t stackSize = 0;
    void (*fn)(void*) = nullptr;
    void* arg = nullptr;
};

namespace
{
thread_local HostFiber* t_current = nullptr;

#ifdef __ANDROID__
void Entry()
{
    HostFiber* f = t_current;   // Fiber_Switch sets it before the switch
#else
void Entry(unsigned lo, unsigned hi)
{
    HostFiber* f = (HostFiber*)(((uintptr_t)hi << 32) | lo);
#endif
    f->fn(f->arg);
    FATAL("fiber function returned");
}
}   // namespace

HostFiber* Fiber_ConvertThread()
{
    t_current = new HostFiber();
    return t_current;
}

HostFiber* Fiber_Create(size_t stackReserve, void (*fn)(void*), void* arg)
{
    HostFiber* f = new HostFiber();
    f->stack = mmap(nullptr, stackReserve, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (f->stack == MAP_FAILED) FATAL("fiber stack allocation failed ({})", strerror(errno));
    // guard page at the bottom: an overflow faults here (reported by the crash handler on its
    // alternate stack) instead of running into whatever is mapped below
    mprotect(f->stack, (size_t)sysconf(_SC_PAGESIZE), PROT_NONE);
    f->stackSize = stackReserve;
    f->fn = fn;
    f->arg = arg;
#ifdef __ANDROID__
    // the frame that Fiber_SwapStack pops when the fiber first runs: it returns to Entry
    uint64_t* frame = (uint64_t*)((uint8_t*)f->stack + stackReserve) - kSavedWords;
    frame[kEntryWord] = (uint64_t)(uintptr_t)&Entry;
    f->sp = frame;
#else
    getcontext(&f->ctx);
    f->ctx.uc_stack.ss_sp = f->stack;
    f->ctx.uc_stack.ss_size = stackReserve;
    f->ctx.uc_link = nullptr;
    uintptr_t p = (uintptr_t)f;
    makecontext(&f->ctx, (void (*)())Entry, 2, (unsigned)(p & 0xFFFFFFFF), (unsigned)(p >> 32));
#endif
    return f;
}

void Fiber_Switch(HostFiber* f)
{
    HostFiber* self = t_current;
    t_current = f;
#ifdef __ANDROID__
    Fiber_SwapStack(&self->sp, f->sp);
#else
    swapcontext(&self->ctx, &f->ctx);
#endif
}

void Fiber_Delete(HostFiber* f)
{
    if (f->stack) munmap(f->stack, f->stackSize);
    delete f;
}
#endif
