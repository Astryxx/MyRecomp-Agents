// C library math the host CPU does in one instruction, with bit-identical results.
#include "memory.h"
#include "../game_addrs.h"

#include <cmath>

// double __ieee754_sqrt(double): the square root of fdlibm. The CPU of the Wii has no square root
// instruction, so this function calculates the result bit by bit. It used the most CPU time of all
// functions in busy places.
//
// The host instruction gives the same result for each finite number from zero up, because the two
// round correctly. A test compared 20 million values, including subnormals. The original function
// handles negative numbers, infinity and NaN, because it sets errno.
PPC_OVERRIDE(ieee754_sqrt)
{
    const double x = ctx.f[1].f64;
    if (x >= 0.0 && std::isfinite(x)) ctx.f[1].f64 = std::sqrt(x);
    else PPC_ORIGINAL(ieee754_sqrt);
}
