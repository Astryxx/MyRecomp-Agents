// Guest setjmp/longjmp.
//
// The recompiler turns every blr into a C++ return, so the game's longjmp (it restores r1,
// r2, r13-r31, f14-f31, CR and LR from the jmp_buf, then blr) would only return to its own
// caller with the wrong stack pointer. MySims Agents uses it for every Lua error
// (luaD_throw -> longjmp to luaD_rawrunprotected's setjmp) and in one C++ decoder class.
//
// tools/recomp.py emits, after each "bl GuestSetjmp":
//     ppc_setjmp_register(guest jmp_buf, &sj); if (setjmp(sj.jb)) ppc_longjmp_landed(ctx);
// with sj in the calling function's C++ frame, which lives exactly as long as the guest frame
// the jmp_buf belongs to. The GuestLongjmp override runs the original (restoring the guest
// registers, r3 = the value) and host-longjmps into that frame, which carries on after the
// "bl GuestSetjmp" as the guest code does on hardware. Host longjmp crosses only recompiled
// frames, which hold nothing to destroy (the interrupt code in threads.cpp does the same).
//
// Entries are keyed by the guest jmp_buf address. A guest buffer is on the stack of the frame
// that called setjmp, so a later setjmp into the same address simply replaces the entry; a
// longjmp to a buffer whose frame has returned is undefined in C as well.
#include "../game_addrs.h"
#include "../log.h"

#include <unordered_map>

namespace
{
// All guest threads run on fibers of one host thread: no lock needed.
std::unordered_map<uint32_t, PPCHostJmp*> s_targets;
uint64_t s_longjmps = 0;
}   // namespace

extern "C" void ppc_setjmp_register(uint32_t guestBuf, PPCHostJmp* host) { s_targets[guestBuf] = host; }

extern "C" void ppc_longjmp_landed(PPCContext& ctx)
{
    if (++s_longjmps <= 3 || s_longjmps % 1000 == 0)
        LOG_DEBUG("guest longjmp #{} landed (r3={}, sp={:08x}, lr={:08x})", s_longjmps, ctx.r[3], ctx.r[1], ctx.lr);
}

// void longjmp(jmp_buf env, int val)
PPC_OVERRIDE(GuestLongjmp)
{
    uint32_t buf = ctx.r[3];
    auto it = s_targets.find(buf);
    if (it == s_targets.end())
        FATAL("guest longjmp to {:08x} (lr {:08x}): no setjmp was recorded for that buffer", buf, ctx.lr);
    PPCHostJmp* target = it->second;
    PPC_ORIGINAL(GuestLongjmp);   // guest registers from the buffer, r3 = val ? val : 1
    longjmp(target->jb, 1);
}
