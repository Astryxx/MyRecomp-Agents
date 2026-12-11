#pragma once
// The boundary between MyRecompAgents.exe (the runtime) and the game module DLL that the
// launcher builds on the player's PC from their own main.dol (runtime/module/).
//
// The module imports nothing and links no C library. Its one export, ppc_module_init,
// receives this table, keeps it, and returns the module's function tables. The hot paths
// (guest memory access, interrupt polling, direct calls between recompiled functions) are
// inlined inside the module by ppc_context.h; only calls into the runtime go through here.
//
// Compiled freestanding in the module (PPC_MODULE) and normally in the runtime. Bump
// kPPCModuleAbi when this struct, PPCContext or PPCRegionCode change: the launcher then
// rebuilds the module (the module key includes it).
#include "ppc_context.h"

constexpr uint32_t kPPCModuleAbi = 1;

struct PPCRuntimeApi
{
    uint32_t abi;    // kPPCModuleAbi
    uint32_t size;   // sizeof(PPCRuntimeApi)

    volatile uint32_t* irqPending;   // g_ppcIrqPending
    const PPCFunc* overrides;        // per runtime/game_addrs.inc entry: ovr_NAME, or null

    // ppc_context.h's runtime hooks, in its order
    void (*call_indirect)(PPCContext& ctx, uint8_t* base, uint32_t addr);
    void (*check_irq)(PPCContext& ctx, uint8_t* base);
    uint32_t (*mmio_read8)(uint32_t ea);
    uint32_t (*mmio_read16)(uint32_t ea);
    uint32_t (*mmio_read32)(uint32_t ea);
    void (*mmio_write8)(uint32_t ea, uint32_t v);
    void (*mmio_write16)(uint32_t ea, uint32_t v);
    void (*mmio_write32)(uint32_t ea, uint32_t v);
    uint32_t (*mfspr)(PPCContext& ctx, uint32_t spr);
    void (*mtspr)(PPCContext& ctx, uint8_t* base, uint32_t spr, uint32_t v);
    uint32_t (*mftb)(PPCContext& ctx, uint32_t tbr);
    void (*mtmsr)(PPCContext& ctx, uint8_t* base, uint32_t v);
    void (*sc)(PPCContext& ctx, uint8_t* base, uint32_t addr);
    void (*rfi)(PPCContext& ctx, uint8_t* base);
    void (*trap)(PPCContext& ctx, uint8_t* base, uint32_t addr, uint32_t to, uint32_t a, uint32_t b);
    void (*illegal)(PPCContext& ctx, uint8_t* base, uint32_t addr, uint32_t insn);
    void (*lswi)(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rd, uint32_t nb);
    void (*stswi)(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rs, uint32_t nb);
    void (*lswx)(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rd);
    void (*stswx)(PPCContext& ctx, uint8_t* base, uint32_t ea, uint32_t rs);
    double (*fres)(double v);
    double (*frsqrte)(double v);
    void (*setjmp_register)(uint32_t guestBuf, PPCHostJmp* host);
    void (*longjmp_landed)(PPCContext& ctx);

    // the C library's setjmp (x64 Windows: _setjmp(jmp_buf, frame); others ignore frame) and the math functions the
    // compiler may call for builtins without an instruction on the baseline x86-64 CPU
    int (*host_setjmp)(void* buf, void* frame);
    double (*floor)(double);
    double (*ceil)(double);
    double (*trunc)(double);
    double (*nearbyint)(double);
    double (*fma)(double, double, double);
};

// exported by the module (extern "C"): keeps api, returns the module's code, or null if
// the ABI or the override list does not match
typedef const PPCRegionCode* (*PPCModuleInitFn)(const PPCRuntimeApi* api);
#define PPC_MODULE_INIT_SYMBOL "ppc_module_init"
