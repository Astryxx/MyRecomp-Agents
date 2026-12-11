// Guest setjmp and longjmp.
//
// The recompiler changes each blr into a C++ return. The longjmp of the game restores r1, r2,
// r13-r31, f14-f31, CR and LR from the jmp_buf and then does a blr. In recompiled code, this would
// return to the caller of longjmp with an incorrect stack pointer. The game uses longjmp for each
// Lua error (luaD_throw to luaD_rawrunprotected) and in one C++ decoder class.
//
// The recompiler writes this code after each "bl GuestSetjmp":
//     ppc_setjmp_register(guest jmp_buf, &sj); if (setjmp(sj.jb)) ppc_longjmp_landed(ctx);
// sj is in the C++ frame of the calling function. This frame exists as long as the guest frame of
// the jmp_buf. The GuestLongjmp override runs the original function, which restores the guest
// registers. Then it does a host longjmp into that frame, and the code continues after the "bl
// GuestSetjmp". The host longjmp goes only across recompiled frames, which have no destructors.
//
// The key of an entry is the address of the guest jmp_buf. A new setjmp with the same address
// replaces the entry. A longjmp to the buffer of a function that has returned is also undefined in
// C.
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
