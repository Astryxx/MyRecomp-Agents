// Support code of the game module DLL, compiled with the generated sources on the player's
// PC (runtime/module/). It provides what ppc_context.h declares but does not inline, by
// forwarding to the runtime's PPCRuntimeApi, and the few C library symbols the compiler
// may call. FREESTANDING (PPC_MODULE): no system headers.
#include "ppc_module_abi.h"

static const PPCRuntimeApi* s_api;

extern "C" {
volatile uint32_t* g_ppcIrqPendingPtr;
int (*g_ppcHostSetjmp)(void*, void*);

void ppc_call_indirect(PPCContext& ctx, uint8_t* base, uint32_t addr) { s_api->call_indirect(ctx, base, addr); }
void ppc_check_irq(PPCContext& ctx, uint8_t* base) { s_api->check_irq(ctx, base); }
uint32_t mmio_read8(uint32_t ea) { return s_api->mmio_read8(ea); }
uint32_t mmio_read16(uint32_t ea) { return s_api->mmio_read16(ea); }
uint32_t mmio_read32(uint32_t ea) { return s_api->mmio_read32(ea); }
void mmio_write8(uint32_t ea, uint32_t v) { s_api->mmio_write8(ea, v); }
void mmio_write16(uint32_t ea, uint32_t v) { s_api->mmio_write16(ea, v); }
void mmio_write32(uint32_t ea, uint32_t v) { s_api->mmio_write32(ea, v); }
uint32_t ppc_mfspr(PPCContext& ctx, uint32_t spr) { return s_api->mfspr(ctx, spr); }
void ppc_mtspr(PPCContext& ctx, uint8_t* base, uint32_t spr, uint32_t v) { s_api->mtspr(ctx, base, spr, v); }
uint32_t ppc_mftb(PPCContext& ctx, uint32_t tbr) { return s_api->mftb(ctx, tbr); }
void ppc_mtmsr(PPCContext& ctx, uint8_t* base, uint32_t v) { s_api->mtmsr(ctx, base, v); }
void ppc_sc(PPCContext& ctx, uint8_t* base, uint32_t addr) { s_api->sc(ctx, base, addr); }
void ppc_rfi(PPCContext& ctx, uint8_t* base) { s_api->rfi(ctx, base); }
void ppc_trap(PPCContext& ctx, uint8_t* base, uint32_t addr, uint32_t to, uint32_t a, uint32_t b) { s_api->trap(ctx, base, addr, to, a, b); }
void ppc_illegal(PPCContext& ctx, uint8_t* base, uint32_t addr, uint32_t insn) { s_api->illegal(ctx, base, addr, insn); }
void ppc_lswi(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rd, uint32_t nb) { s_api->lswi(ctx, base, ea, rd, nb); }
void ppc_stswi(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rs, uint32_t nb) { s_api->stswi(ctx, base, ea, rs, nb); }
void ppc_lswx(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rd) { s_api->lswx(ctx, base, ea, rd); }
void ppc_stswx(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rs) { s_api->stswx(ctx, base, ea, rs); }
double ppc_fres(double v) { return s_api->fres(v); }
double ppc_frsqrte(double v) { return s_api->frsqrte(v); }
void ppc_setjmp_register(uint32_t guestBuf, PPCHostJmp* host) { s_api->setjmp_register(guestBuf, host); }
void ppc_longjmp_landed(PPCContext& ctx) { s_api->longjmp_landed(ctx); }

// setjmp must run in its caller's frame: a jump (not a call) to the C library's setjmp
// leaves the return address and every register as the generated code set them.
#ifdef _WIN32
__attribute__((naked)) int _setjmp(void*, void*)
#else
__attribute__((naked)) int ppc_host_setjmp(void*)
#endif
{
#if defined(__x86_64__)
    asm volatile("jmpq *g_ppcHostSetjmp(%rip)");
#elif defined(__aarch64__)
    asm volatile("adrp x16, g_ppcHostSetjmp\n\t"
                 "ldr x16, [x16, :lo12:g_ppcHostSetjmp]\n\t"
                 "br x16");
#else
#error "no host setjmp for this CPU"
#endif
}

// The compiler may lower struct copies and builtins to these calls (the names in parentheses:
// ppc_context.h defines function-like macros of the same names). Volatile, so the loops
// are not turned back into calls to themselves.
void*(memcpy)(void* dst, const void* src, size_t n)
{
    volatile uint8_t* d = (volatile uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    while (n--) *d++ = *s++;
    return dst;
}
void*(memmove)(void* dst, const void* src, size_t n)
{
    volatile uint8_t* d = (volatile uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    if (d < s)
        while (n--) *d++ = *s++;
    else
        while (n--) d[n] = s[n];
    return dst;
}
void*(memset)(void* dst, int v, size_t n)
{
    volatile uint8_t* d = (volatile uint8_t*)dst;
    while (n--) *d++ = (uint8_t)v;
    return dst;
}
int(memcmp)(const void* a, const void* b, size_t n)
{
    const uint8_t* x = (const uint8_t*)a;
    const uint8_t* y = (const uint8_t*)b;
    for (; n; n--, x++, y++)
        if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}
double(floor)(double v) { return (s_api->floor)(v); }
double(ceil)(double v) { return (s_api->ceil)(v); }
double(trunc)(double v) { return (s_api->trunc)(v); }
double(nearbyint)(double v) { return (s_api->nearbyint)(v); }
double(fma)(double a, double b, double c) { return s_api->fma(a, b, c); }

#ifdef _WIN32
// referenced by MSVC-ABI objects that use floating point
int _fltused = 0;

// Stack probe for frames larger than a page (frame size in rax; only flags may change):
// Windows grows thread stacks through a guard page, so such a frame must touch each page
// in order. Same algorithm as the C library's __chkstk, which the module cannot link.
__attribute__((naked)) void __chkstk()
{
    asm volatile(
        "pushq %rcx\n\t"
        "pushq %rax\n\t"
        "leaq 24(%rsp), %rcx\n\t"
        "cmpq $0x1000, %rax\n\t"
        "jb 2f\n\t"
        "1:\n\t"
        "subq $0x1000, %rcx\n\t"
        "orq $0, (%rcx)\n\t"
        "subq $0x1000, %rax\n\t"
        "cmpq $0x1000, %rax\n\t"
        "ja 1b\n\t"
        "2:\n\t"
        "subq %rax, %rcx\n\t"
        "orq $0, (%rcx)\n\t"
        "popq %rax\n\t"
        "popq %rcx\n\t"
        "retq");
}
#endif   // _WIN32
}   // extern "C"

// generated (ppc_module_ovr.cpp): the module's code, and binds the ovr_NAME forwarders
// to api->overrides; false if one the code needs is missing
extern const PPCRegionCode& ppc_module_code();
extern bool ppc_module_bind_overrides(const PPCFunc* overrides);

#ifdef _WIN32
#define PPC_MODULE_EXPORT __declspec(dllexport)
#else
#define PPC_MODULE_EXPORT __attribute__((visibility("default")))
#endif
extern "C" PPC_MODULE_EXPORT const PPCRegionCode* ppc_module_init(const PPCRuntimeApi* api)
{
    if (!api || api->abi != kPPCModuleAbi || api->size != sizeof(PPCRuntimeApi)) return nullptr;
    s_api = api;
    g_ppcIrqPendingPtr = api->irqPending;
    g_ppcHostSetjmp = api->host_setjmp;
    if (!ppc_module_bind_overrides(api->overrides)) return nullptr;
    return &ppc_module_code();
}
