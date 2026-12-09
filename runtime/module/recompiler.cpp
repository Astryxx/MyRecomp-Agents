// PowerPC (Gekko/Broadway) main.dol -> C++: the port of tools/ppc.py (decoder) and
// tools/recomp.py (code generation) that runs on the player's PC. Every function's text
// must stay the same as recomp.py's; tools/check_recompiler.py compares them.
#include "recompiler.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>

namespace
{
// ------------------------------------------------------------------ decoder (tools/ppc.py)
#define PPC_OPS(X)                                                                                            \
    X(illegal, "illegal") X(twi, "twi") X(mulli, "mulli") X(subfic, "subfic") X(cmpli, "cmpli") X(cmpi, "cmpi") \
    X(addic, "addic") X(addic_, "addic.") X(addi, "addi") X(addis, "addis") X(bc, "bc") X(sc, "sc") X(b, "b")    \
    X(rlwimi, "rlwimi") X(rlwinm, "rlwinm") X(rlwnm, "rlwnm") X(ori, "ori") X(oris, "oris") X(xori, "xori")      \
    X(xoris, "xoris") X(andi_, "andi.") X(andis_, "andis.") X(lwz, "lwz") X(lwzu, "lwzu") X(lbz, "lbz")         \
    X(lbzu, "lbzu") X(stw, "stw") X(stwu, "stwu") X(stb, "stb") X(stbu, "stbu") X(lhz, "lhz") X(lhzu, "lhzu")   \
    X(lha, "lha") X(lhau, "lhau") X(sth, "sth") X(sthu, "sthu") X(lmw, "lmw") X(stmw, "stmw") X(lfs, "lfs")     \
    X(lfsu, "lfsu") X(lfd, "lfd") X(lfdu, "lfdu") X(stfs, "stfs") X(stfsu, "stfsu") X(stfd, "stfd")             \
    X(stfdu, "stfdu") X(psq_l, "psq_l") X(psq_lu, "psq_lu") X(psq_st, "psq_st") X(psq_stu, "psq_stu")           \
    X(mcrf, "mcrf") X(bclr, "bclr") X(crnor, "crnor") X(rfi, "rfi") X(crandc, "crandc") X(isync, "isync")       \
    X(crxor, "crxor") X(crnand, "crnand") X(crand, "crand") X(creqv, "creqv") X(crorc, "crorc") X(cror, "cror") \
    X(bcctr, "bcctr") X(subfc, "subfc") X(addc, "addc") X(mulhwu, "mulhwu") X(subf, "subf") X(mulhw, "mulhw")   \
    X(neg, "neg") X(subfe, "subfe") X(adde, "adde") X(subfze, "subfze") X(addze, "addze") X(subfme, "subfme")   \
    X(addme, "addme") X(mullw, "mullw") X(add, "add") X(divwu, "divwu") X(divw, "divw") X(cmp, "cmp")           \
    X(tw, "tw") X(mfcr, "mfcr") X(lwarx, "lwarx") X(lwzx, "lwzx") X(slw, "slw") X(cntlzw, "cntlzw")             \
    X(and_, "and") X(cmpl, "cmpl") X(dcbst, "dcbst") X(lwzux, "lwzux") X(andc, "andc") X(mfmsr, "mfmsr")        \
    X(dcbf, "dcbf") X(lbzx, "lbzx") X(lbzux, "lbzux") X(nor, "nor") X(mtcrf, "mtcrf") X(mtmsr, "mtmsr")         \
    X(stwcx_, "stwcx.") X(stwx, "stwx") X(stwux, "stwux") X(mtsr, "mtsr") X(stbx, "stbx") X(mtsrin, "mtsrin")   \
    X(dcbtst, "dcbtst") X(stbux, "stbux") X(dcbt, "dcbt") X(lhzx, "lhzx") X(eqv, "eqv") X(tlbie, "tlbie")       \
    X(eciwx, "eciwx") X(lhzux, "lhzux") X(xor_, "xor") X(mfspr, "mfspr") X(lhax, "lhax") X(tlbia, "tlbia")      \
    X(mftb, "mftb") X(lhaux, "lhaux") X(sthx, "sthx") X(orc, "orc") X(ecowx, "ecowx") X(sthux, "sthux")         \
    X(or_, "or") X(mtspr, "mtspr") X(dcbi, "dcbi") X(nand, "nand") X(mcrxr, "mcrxr") X(lswx, "lswx")            \
    X(lwbrx, "lwbrx") X(lfsx, "lfsx") X(srw, "srw") X(tlbsync, "tlbsync") X(lfsux, "lfsux") X(mfsr, "mfsr")     \
    X(lswi, "lswi") X(sync, "sync") X(lfdx, "lfdx") X(lfdux, "lfdux") X(mfsrin, "mfsrin") X(stswx, "stswx")     \
    X(stwbrx, "stwbrx") X(stfsx, "stfsx") X(stfsux, "stfsux") X(stswi, "stswi") X(stfdx, "stfdx")               \
    X(stfdux, "stfdux") X(lhbrx, "lhbrx") X(sraw, "sraw") X(srawi, "srawi") X(eieio, "eieio")                   \
    X(sthbrx, "sthbrx") X(extsh, "extsh") X(extsb, "extsb") X(icbi, "icbi") X(stfiwx, "stfiwx") X(dcbz, "dcbz") \
    X(fdivs, "fdivs") X(fsubs, "fsubs") X(fadds, "fadds") X(fsqrts, "fsqrts") X(fres, "fres") X(fmuls, "fmuls") \
    X(fmsubs, "fmsubs") X(fmadds, "fmadds") X(fnmsubs, "fnmsubs") X(fnmadds, "fnmadds") X(fdiv, "fdiv")         \
    X(fsub, "fsub") X(fadd, "fadd") X(fsqrt, "fsqrt") X(fsel, "fsel") X(fmul, "fmul") X(frsqrte, "frsqrte")     \
    X(fmsub, "fmsub") X(fmadd, "fmadd") X(fnmsub, "fnmsub") X(fnmadd, "fnmadd") X(fcmpu, "fcmpu")               \
    X(frsp, "frsp") X(fctiw, "fctiw") X(fctiwz, "fctiwz") X(fcmpo, "fcmpo") X(mtfsb1, "mtfsb1")                 \
    X(fneg, "fneg") X(mcrfs, "mcrfs") X(mtfsb0, "mtfsb0") X(fmr, "fmr") X(mtfsfi, "mtfsfi") X(fnabs, "fnabs")   \
    X(fabs, "fabs") X(mffs, "mffs") X(mtfsf, "mtfsf") X(ps_cmpu0, "ps_cmpu0") X(ps_cmpo0, "ps_cmpo0")           \
    X(ps_neg, "ps_neg") X(ps_cmpu1, "ps_cmpu1") X(ps_mr, "ps_mr") X(ps_cmpo1, "ps_cmpo1") X(ps_nabs, "ps_nabs") \
    X(ps_abs, "ps_abs") X(ps_merge00, "ps_merge00") X(ps_merge01, "ps_merge01") X(ps_merge10, "ps_merge10")    \
    X(ps_merge11, "ps_merge11") X(dcbz_l, "dcbz_l") X(psq_lx, "psq_lx") X(psq_lux, "psq_lux")                   \
    X(psq_stx, "psq_stx") X(psq_stux, "psq_stux") X(ps_sum0, "ps_sum0") X(ps_sum1, "ps_sum1")                   \
    X(ps_muls0, "ps_muls0") X(ps_muls1, "ps_muls1") X(ps_madds0, "ps_madds0") X(ps_madds1, "ps_madds1")         \
    X(ps_div, "ps_div") X(ps_sub, "ps_sub") X(ps_add, "ps_add") X(ps_sel, "ps_sel") X(ps_res, "ps_res")         \
    X(ps_mul, "ps_mul") X(ps_rsqrte, "ps_rsqrte") X(ps_msub, "ps_msub") X(ps_madd, "ps_madd")                   \
    X(ps_nmsub, "ps_nmsub") X(ps_nmadd, "ps_nmadd")

enum class Op : uint16_t
{
#define X(e, s) e,
    PPC_OPS(X)
#undef X
};
const char* const kOpName[] = {
#define X(e, s) s,
    PPC_OPS(X)
#undef X
};

int32_t Sext(uint32_t v, int bits)
{
    uint32_t m = 1u << (bits - 1);
    return (int32_t)((v ^ m) - m);
}

struct Insn
{
    uint32_t w = 0;
    Op op = Op::illegal;
    bool rc = false, oe = false;

    uint32_t rd() const { return (w >> 21) & 31; }
    uint32_t crfd() const { return (w >> 23) & 7; }
    uint32_t ra() const { return (w >> 16) & 31; }
    uint32_t crfs() const { return (w >> 18) & 7; }
    uint32_t rb() const { return (w >> 11) & 31; }
    uint32_t rcf() const { return (w >> 6) & 31; }   // rc_ / frc / mb
    uint32_t me() const { return (w >> 1) & 31; }
    int32_t simm() const { return Sext(w & 0xFFFF, 16); }
    uint32_t uimm() const { return w & 0xFFFF; }
    uint32_t bo() const { return (w >> 21) & 31; }
    uint32_t bi() const { return (w >> 16) & 31; }
    int32_t bd() const { return Sext(w & 0xFFFC, 16); }
    int32_t li() const { return Sext(w & 0x03FFFFFC, 26); }
    uint32_t aa() const { return (w >> 1) & 1; }
    uint32_t lk() const { return w & 1; }
    uint32_t spr() const { uint32_t s = (w >> 11) & 0x3FF; return ((s & 0x1F) << 5) | (s >> 5); }
    uint32_t crm() const { return (w >> 12) & 0xFF; }
    uint32_t fm() const { return (w >> 17) & 0xFF; }
    uint32_t sr() const { return (w >> 16) & 15; }
    uint32_t nb() const { return (w >> 11) & 31; }
    uint32_t to() const { return (w >> 21) & 31; }
    int32_t ps_d() const { return Sext(w & 0xFFF, 12); }
    uint32_t ps_w() const { return (w >> 15) & 1; }
    uint32_t ps_i() const { return (w >> 12) & 7; }
    uint32_t psx_w() const { return (w >> 10) & 1; }
    uint32_t psx_i() const { return (w >> 7) & 7; }
};

struct Tables
{
    Op primary[64], op19[1024], op31xo[512], op31[1024], op59[32], op63a[32], op63x[1024], op4x[1024], op46[64], op4a[32];
    Tables()
    {
        for (Op* t : { primary, op19, op31, op63x, op4x }) std::fill(t, t + (t == primary ? 64 : 1024), Op::illegal);
        std::fill(op31xo, op31xo + 512, Op::illegal);
        std::fill(op59, op59 + 32, Op::illegal);
        std::fill(op63a, op63a + 32, Op::illegal);
        std::fill(op46, op46 + 64, Op::illegal);
        std::fill(op4a, op4a + 32, Op::illegal);
        using enum Op;
        auto set = [](Op* t, std::initializer_list<std::pair<int, Op>> l) { for (auto& [k, v] : l) t[k] = v; };
        set(primary, { { 3, twi }, { 7, mulli }, { 8, subfic }, { 10, cmpli }, { 11, cmpi }, { 12, addic }, { 13, addic_ },
                       { 14, addi }, { 15, addis }, { 16, bc }, { 17, sc }, { 18, b }, { 20, rlwimi }, { 21, rlwinm },
                       { 23, rlwnm }, { 24, ori }, { 25, oris }, { 26, xori }, { 27, xoris }, { 28, andi_ }, { 29, andis_ },
                       { 32, lwz }, { 33, lwzu }, { 34, lbz }, { 35, lbzu }, { 36, stw }, { 37, stwu }, { 38, stb },
                       { 39, stbu }, { 40, lhz }, { 41, lhzu }, { 42, lha }, { 43, lhau }, { 44, sth }, { 45, sthu },
                       { 46, lmw }, { 47, stmw }, { 48, lfs }, { 49, lfsu }, { 50, lfd }, { 51, lfdu }, { 52, stfs },
                       { 53, stfsu }, { 54, stfd }, { 55, stfdu }, { 56, psq_l }, { 57, psq_lu }, { 60, psq_st },
                       { 61, psq_stu } });
        set(op19, { { 0, mcrf }, { 16, bclr }, { 33, crnor }, { 50, rfi }, { 129, crandc }, { 150, isync }, { 193, crxor },
                    { 225, crnand }, { 257, crand }, { 289, creqv }, { 417, crorc }, { 449, cror }, { 528, bcctr } });
        set(op31xo, { { 8, subfc }, { 10, addc }, { 11, mulhwu }, { 40, subf }, { 75, mulhw }, { 104, neg }, { 136, subfe },
                      { 138, adde }, { 200, subfze }, { 202, addze }, { 232, subfme }, { 234, addme }, { 235, mullw },
                      { 266, add }, { 459, divwu }, { 491, divw } });
        set(op31, { { 0, cmp }, { 4, tw }, { 19, mfcr }, { 20, lwarx }, { 23, lwzx }, { 24, slw }, { 26, cntlzw }, { 28, and_ },
                    { 32, cmpl }, { 54, dcbst }, { 55, lwzux }, { 60, andc }, { 83, mfmsr }, { 86, dcbf }, { 87, lbzx },
                    { 119, lbzux }, { 124, nor }, { 144, mtcrf }, { 146, mtmsr }, { 150, stwcx_ }, { 151, stwx },
                    { 183, stwux }, { 210, mtsr }, { 215, stbx }, { 242, mtsrin }, { 246, dcbtst }, { 247, stbux },
                    { 278, dcbt }, { 279, lhzx }, { 284, eqv }, { 306, tlbie }, { 310, eciwx }, { 311, lhzux }, { 316, xor_ },
                    { 339, mfspr }, { 343, lhax }, { 370, tlbia }, { 371, mftb }, { 375, lhaux }, { 407, sthx }, { 412, orc },
                    { 438, ecowx }, { 439, sthux }, { 444, or_ }, { 467, mtspr }, { 470, dcbi }, { 476, nand },
                    { 512, mcrxr }, { 533, lswx }, { 534, lwbrx }, { 535, lfsx }, { 536, srw }, { 566, tlbsync },
                    { 567, lfsux }, { 595, mfsr }, { 597, lswi }, { 598, sync }, { 599, lfdx }, { 631, lfdux },
                    { 659, mfsrin }, { 661, stswx }, { 662, stwbrx }, { 663, stfsx }, { 695, stfsux }, { 725, stswi },
                    { 727, stfdx }, { 759, stfdux }, { 790, lhbrx }, { 792, sraw }, { 824, srawi }, { 854, eieio },
                    { 918, sthbrx }, { 922, extsh }, { 954, extsb }, { 982, icbi }, { 983, stfiwx }, { 1014, dcbz } });
        set(op59, { { 18, fdivs }, { 20, fsubs }, { 21, fadds }, { 22, fsqrts }, { 24, fres }, { 25, fmuls }, { 28, fmsubs },
                    { 29, fmadds }, { 30, fnmsubs }, { 31, fnmadds } });
        set(op63a, { { 18, fdiv }, { 20, fsub }, { 21, fadd }, { 22, fsqrt }, { 23, fsel }, { 25, fmul }, { 26, frsqrte },
                     { 28, fmsub }, { 29, fmadd }, { 30, fnmsub }, { 31, fnmadd } });
        set(op63x, { { 0, fcmpu }, { 12, frsp }, { 14, fctiw }, { 15, fctiwz }, { 32, fcmpo }, { 38, mtfsb1 }, { 40, fneg },
                     { 64, mcrfs }, { 70, mtfsb0 }, { 72, fmr }, { 134, mtfsfi }, { 136, fnabs }, { 264, fabs }, { 583, mffs },
                     { 711, mtfsf } });
        set(op4x, { { 0, ps_cmpu0 }, { 32, ps_cmpo0 }, { 40, ps_neg }, { 64, ps_cmpu1 }, { 72, ps_mr }, { 96, ps_cmpo1 },
                    { 136, ps_nabs }, { 264, ps_abs }, { 528, ps_merge00 }, { 560, ps_merge01 }, { 592, ps_merge10 },
                    { 624, ps_merge11 }, { 1014, dcbz_l } });
        set(op46, { { 6, psq_lx }, { 38, psq_lux }, { 7, psq_stx }, { 39, psq_stux } });
        set(op4a, { { 10, ps_sum0 }, { 11, ps_sum1 }, { 12, ps_muls0 }, { 13, ps_muls1 }, { 14, ps_madds0 }, { 15, ps_madds1 },
                    { 18, ps_div }, { 20, ps_sub }, { 21, ps_add }, { 23, ps_sel }, { 24, ps_res }, { 25, ps_mul },
                    { 26, ps_rsqrte }, { 28, ps_msub }, { 29, ps_madd }, { 30, ps_nmsub }, { 31, ps_nmadd } });
    }
};

Insn Decode(uint32_t w)
{
    static const Tables t;
    Insn i;
    i.w = w;
    uint32_t p = w >> 26;
    bool rc = w & 1;
    if (t.primary[p] != Op::illegal)
    {
        i.op = t.primary[p];
        if (p == 20 || p == 21 || p == 23) i.rc = rc;
        else i.rc = i.op == Op::addic_ || i.op == Op::andi_ || i.op == Op::andis_;
        return i;
    }
    uint32_t xo10 = (w >> 1) & 0x3FF;
    switch (p)
    {
    case 19: i.op = t.op19[xo10]; return i;
    case 31:
    {
        uint32_t xo9 = (w >> 1) & 0x1FF;
        if (t.op31xo[xo9] != Op::illegal && t.op31[xo10] == Op::illegal)
        {
            i.op = t.op31xo[xo9];
            i.rc = rc;
            i.oe = (w & 0x400) != 0;
            return i;
        }
        i.op = t.op31[xo10];
        if (i.op == Op::illegal) return i;
        i.rc = i.op == Op::stwcx_ ? true : rc;
        return i;
    }
    case 59: i.op = t.op59[(w >> 1) & 31]; i.rc = rc; return i;
    case 63:
        i.op = t.op63x[xo10] != Op::illegal ? t.op63x[xo10] : t.op63a[(w >> 1) & 31];
        i.rc = rc;
        return i;
    case 4:
        if (t.op4x[xo10] != Op::illegal) { i.op = t.op4x[xo10]; i.rc = rc; return i; }
        if (t.op46[(w >> 1) & 0x3F] != Op::illegal) { i.op = t.op46[(w >> 1) & 0x3F]; return i; }
        i.op = t.op4a[(w >> 1) & 31];
        i.rc = rc;
        return i;
    }
    return i;
}

// ------------------------------------------------------------------ text helpers
std::string H(uint32_t v)   // recomp.py h(): 0x + upper-case hex
{
    char b[16];
    int n = snprintf(b, sizeof b, "0x%X", v);
    return std::string(b, n);
}
std::string Hex8(uint32_t v)
{
    char b[16];
    int n = snprintf(b, sizeof b, "%08X", v);
    return std::string(b, n);
}
std::string D(int64_t v) { return std::to_string(v); }

uint32_t Mask32(uint32_t mb, uint32_t me)
{
    if (mb <= me) return (0xFFFFFFFFu >> mb) & (0xFFFFFFFFu << (31 - me));
    return (0xFFFFFFFFu >> mb) | (0xFFFFFFFFu << (31 - me));
}

// ------------------------------------------------------------------ main.dol
struct Dol
{
    struct Section { uint32_t addr, size; const uint8_t* data; };
    std::vector<Section> sections;
    bool Load(const uint8_t* d, size_t n)
    {
        if (n < 0x100) return false;
        auto be = [&](size_t o) { return (uint32_t)d[o] << 24 | (uint32_t)d[o + 1] << 16 | (uint32_t)d[o + 2] << 8 | d[o + 3]; };
        for (int i = 0; i < 18; i++)
        {
            uint32_t off = be(4 * i), addr = be(72 + 4 * i), size = be(144 + 4 * i);
            if (!size) continue;
            if ((uint64_t)off + size > n) return false;
            sections.push_back({ addr, size, d + off });
        }
        return true;
    }
    bool Read32(uint32_t a, uint32_t& v) const
    {
        for (const Section& s : sections)
            if (a >= s.addr && a - s.addr < s.size && a - s.addr + 4 <= s.size)
            {
                const uint8_t* p = s.data + (a - s.addr);
                v = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
                return true;
            }
        return false;
    }
};

struct Func { uint32_t start, end; };

// ------------------------------------------------------------------ code generation (recomp.py)
struct Recompiler
{
    const RecompInput& in;
    Dol dol;
    std::vector<Func> funcs;
    std::vector<uint8_t> isStart;   // bitmap over [lo, hi)
    uint32_t lo = 0, hi = 0;
    std::unordered_map<uint32_t, std::vector<uint32_t>> jt;
    std::map<uint32_t, std::string> overrides;   // address -> name, sorted by address
    uint32_t setjmp = 0;
    bool haveSetjmp = false;

    explicit Recompiler(const RecompInput& i) : in(i) {}
    bool IsFunc(uint32_t a) const { return a >= lo && a < hi && !(a & 3) && isStart[(a - lo) >> 2]; }
};

// r1 stack, r2/r13 small data: never MMIO
bool Safe(int reg) { return reg == 1 || reg == 2 || reg == 13; }

struct FuncGen
{
    const Recompiler& rc;
    uint32_t start, end;
    std::vector<uint8_t> labels;
    std::string out;
    int setjmps = 0;
    bool ok = true;

    FuncGen(const Recompiler& r, const Func& f) : rc(r), start(f.start), end(f.end), labels((f.end - f.start) / 4) {}

    bool Inside(uint32_t t) const { return t >= start && t < end; }
    bool IsLabel(uint32_t a) const { return Inside(a) && !(a & 3) && labels[(a - start) >> 2]; }
    void AddLabel(uint32_t t) { if (!(t & 3)) labels[(t - start) >> 2] = 1; }
    void E(const std::string& s) { out += '\t'; out += s; out += '\n'; }

    static std::string R(uint32_t n) { return "ctx.r[" + D(n) + "]"; }
    static std::string Ra0(uint32_t n) { return n == 0 ? "0" : R(n); }
    static std::string F(uint32_t n) { return "ctx.f[" + D(n) + "].f64"; }

    static std::string Ld(int size, const std::string& ea, int breg, bool sign = false)
    {
        std::string fn = size == 1 ? "ld8" : size == 2 ? "ld16" : "ld32";
        if (Safe(breg)) fn += 'n';
        std::string e = fn + "(base, " + ea + ")";
        if (sign && size == 2) e = "(uint32_t)(int32_t)(int16_t)" + e;
        return e;
    }
    static std::string St(int size, const std::string& ea, const std::string& val, int breg)
    {
        std::string fn = size == 1 ? "st8" : size == 2 ? "st16" : "st32";
        if (Safe(breg)) fn += 'n';
        return fn + "(base, " + ea + ", " + val + ");";
    }
    void CrRecord(const std::string& v) { E("PPC_CR0(" + v + ");"); }

    void Call(uint32_t target, uint32_t ret)
    {
        if (rc.haveSetjmp && target == rc.setjmp)
        {
            std::string n = D(setjmps++);
            E("{ uint32_t sjbuf_ = ctx.r[3]; ctx.lr = " + H(ret) + "; fn_" + Hex8(target) + "(ctx, base); ppc_setjmp_register(sjbuf_, &sj_" +
              n + "); if (setjmp(sj_" + n + ".jb)) ppc_longjmp_landed(ctx); }");
            return;
        }
        E("ctx.lr = " + H(ret) + "; fn_" + Hex8(target) + "(ctx, base);");
    }
    std::string Tailcall(uint32_t t) const
    {
        if (rc.IsFunc(t)) return "{ fn_" + Hex8(t) + "(ctx, base); return; }";
        return "{ PPC_CALL_INDIRECT(" + H(t) + "); return; }";
    }
    static void Cond(uint32_t bo, uint32_t bi, std::string& pre, std::string& c)
    {
        pre.clear();
        c.clear();
        if (!(bo & 4))
        {
            pre = "--ctx.ctr; ";
            c = (bo & 2) ? "ctx.ctr == 0" : "ctx.ctr != 0";
        }
        if (!(bo & 0x10))
        {
            if (!c.empty()) c += " && ";
            c += (bo & 8) ? "ctx.cr[" + D(bi) + "]" : "!ctx.cr[" + D(bi) + "]";
        }
        if (c.empty()) c = "true";
    }
    std::string Goto(uint32_t a, uint32_t t)
    {
        if (Inside(t))
        {
            AddLabel(t);
            return std::string("{ ") + (t <= a ? "PPC_CHECK_IRQ(); " : "") + "goto loc_" + Hex8(t) + "; }";
        }
        return Tailcall(t);
    }

    bool Read(uint32_t a, uint32_t& w)
    {
        if (rc.dol.Read32(a, w)) return true;
        ok = false;
        return false;
    }

    std::string Gen(bool overridden)
    {
        for (uint32_t a = start; a < end; a += 4)
        {
            uint32_t w;
            if (!Read(a, w)) return {};
            Insn i = Decode(w);
            if ((i.op == Op::b || i.op == Op::bc) && !i.lk())
            {
                uint32_t t = i.op == Op::b ? (i.aa() ? (uint32_t)i.li() : a + i.li()) : (i.aa() ? (uint32_t)i.bd() : a + i.bd());
                if (Inside(t)) AddLabel(t);
            }
            auto it = rc.jt.find(a);
            if (it != rc.jt.end())
                for (uint32_t t : it->second)
                    if (Inside(t)) AddLabel(t);
        }
        bool lastTerm = false;
        for (uint32_t a = start; a < end; a += 4)
        {
            uint32_t w;
            Read(a, w);
            if (IsLabel(a)) out += "loc_" + Hex8(a) + ":\n";
            lastTerm = Insn_(a, Decode(w));
        }
        if (!lastTerm) E(Tailcall(end));   // falls through into the next function
        std::string sj;
        for (int n = 0; n < setjmps; n++) sj += "\tPPCHostJmp sj_" + D(n) + ";\n";
        return "PPC_GEN_FUNC(fn_" + Hex8(start) + (overridden ? "_impl" : "") + ") {\n\tPPC_FUNC_PROLOGUE(); PPC_COUNT_CALL(0x" + Hex8(start) +
               ");\n" + sj + out + "}\n";
    }

    // One instruction; true if control never falls through.
    bool Insn_(uint32_t a, const Insn& i)
    {
        using enum Op;
        const Op op = i.op;
        const uint32_t nxt = a + 4;
        std::string pre, c;

        // ------------------------------------------------------ branches
        switch (op)
        {
        case b:
        {
            uint32_t t = i.aa() ? (uint32_t)i.li() : a + i.li();
            if (i.lk())
            {
                if (t == nxt) { E("ctx.lr = " + H(nxt) + ";"); return false; }
                if (rc.IsFunc(t)) Call(t, nxt);
                else E("ctx.lr = " + H(nxt) + "; PPC_CALL_INDIRECT(" + H(t) + ");");
                return false;
            }
            E(Goto(a, t));
            return true;
        }
        case bc:
        {
            uint32_t t = i.aa() ? (uint32_t)i.bd() : a + i.bd();
            Cond(i.bo(), i.bi(), pre, c);
            if (i.lk())
            {
                if (rc.IsFunc(t)) E(pre + "if (" + c + ") { ctx.lr = " + H(nxt) + "; fn_" + Hex8(t) + "(ctx, base); }");
                else E(pre + "if (" + c + ") { ctx.lr = " + H(nxt) + "; PPC_CALL_INDIRECT(" + H(t) + "); }");
                return false;
            }
            if (c == "true") { E(pre + Goto(a, t)); return true; }
            E(pre + "if (" + c + ") " + Goto(a, t));
            return false;
        }
        case bclr:
            Cond(i.bo(), i.bi(), pre, c);
            if (i.lk())
            {
                E(pre + "if (" + c + ") { uint32_t t_ = ctx.lr; ctx.lr = " + H(nxt) + "; PPC_CALL_INDIRECT(t_); }");
                return false;
            }
            if (c == "true") { E(pre + "return;"); return true; }
            E(pre + "if (" + c + ") return;");
            return false;
        case bcctr:
        {
            Cond(i.bo(), i.bi(), pre, c);
            if (i.lk())
            {
                E(pre + "if (" + c + ") { ctx.lr = " + H(nxt) + "; PPC_CALL_INDIRECT(ctx.ctr); }");
                return false;
            }
            auto it = rc.jt.find(a);
            if (it != rc.jt.end())
            {
                std::vector<uint32_t> ts = it->second;
                std::sort(ts.begin(), ts.end());
                ts.erase(std::unique(ts.begin(), ts.end()), ts.end());
                std::string body = "switch (ctx.ctr) {";
                for (uint32_t t : ts) body += "\n\t\tcase " + H(t) + ": " + Goto(a, t);
                body += "\n\t\tdefault: { PPC_CALL_INDIRECT(ctx.ctr); return; }";
                body += "\n\t\t}";
                if (c != "true")
                {
                    E(pre + "if (" + c + ") {\n\t" + body + "\n\t}");
                    return false;
                }
                E(pre + body);
                return true;
            }
            if (c == "true") { E(pre + "{ PPC_CALL_INDIRECT(ctx.ctr); return; }"); return true; }
            E(pre + "if (" + c + ") { PPC_CALL_INDIRECT(ctx.ctr); return; }");
            return false;
        }
        case rfi: E("ppc_rfi(ctx, base); return;"); return true;
        case sc: E("ppc_sc(ctx, base, " + H(a) + ");"); return false;
        default: break;
        }

        // ------------------------------------------------------ integer arithmetic
        const uint32_t d = i.rd(), A = i.ra(), B = i.rb(), S = i.rd();
        const bool rcf = i.rc;
        switch (op)
        {
        case addi:
            E(A == 0 ? R(d) + " = " + H(i.simm()) + ";" : R(d) + " = " + R(A) + " + " + H(i.simm()) + ";");
            return false;
        case addis:
        {
            uint32_t v = (uint32_t)i.simm() << 16;
            E(A == 0 ? R(d) + " = " + H(v) + ";" : R(d) + " = " + R(A) + " + " + H(v) + ";");
            return false;
        }
        case addic:
        case addic_:
            E("{ uint64_t t_ = (uint64_t)" + R(A) + " + " + H(i.simm()) + "u; " + R(d) + " = (uint32_t)t_; ctx.xer_ca = (uint8_t)(t_ >> 32); }");
            if (op == addic_) CrRecord(R(d));
            return false;
        case subfic:
            E("{ uint64_t t_ = (uint64_t)(uint32_t)~" + R(A) + " + " + H(i.simm()) + "u + 1; " + R(d) +
              " = (uint32_t)t_; ctx.xer_ca = (uint8_t)(t_ >> 32); }");
            return false;
        case mulli: E(R(d) + " = (uint32_t)((int32_t)" + R(A) + " * " + D(i.simm()) + ");"); return false;
        case cmpi: E("PPC_CMPS(" + D(i.crfd()) + ", (int32_t)" + R(A) + ", " + D(i.simm()) + ");"); return false;
        case cmpli: E("PPC_CMPU(" + D(i.crfd()) + ", " + R(A) + ", " + H(i.uimm()) + "u);"); return false;
        case cmp: E("PPC_CMPS(" + D(i.crfd()) + ", (int32_t)" + R(A) + ", (int32_t)" + R(B) + ");"); return false;
        case cmpl: E("PPC_CMPU(" + D(i.crfd()) + ", " + R(A) + ", " + R(B) + ");"); return false;
        case ori: case oris: case xori: case xoris: case andi_: case andis_:
        {
            uint32_t v = (op == oris || op == xoris || op == andis_) ? i.uimm() << 16 : i.uimm();
            const char* o = (op == ori || op == oris) ? "|" : (op == xori || op == xoris) ? "^" : "&";
            if (o[0] == '|' && v == 0 && S == A) { E("PPC_NOP();"); return false; }
            E(R(A) + " = " + R(S) + " " + o + " " + H(v) + ";");
            if (op == andi_ || op == andis_) CrRecord(R(A));
            return false;
        }
        case rlwinm: case rlwimi: case rlwnm:
        {
            uint32_t m = Mask32(i.rcf(), i.me());
            uint32_t sh = i.rb();
            std::string rot = op == rlwnm ? "ppc_rotl32(" + R(S) + ", " + R(B) + " & 31)" : sh ? "ppc_rotl32(" + R(S) + ", " + D(sh) + ")" : R(S);
            if (op == rlwimi) E(R(A) + " = (" + rot + " & " + H(m) + ") | (" + R(A) + " & " + H(~m) + ");");
            else if (m == 0xFFFFFFFF) E(R(A) + " = " + rot + ";");
            else E(R(A) + " = " + rot + " & " + H(m) + ";");
            if (rcf) CrRecord(R(A));
            return false;
        }
        case add: case subf: case addc: case subfc: case adde: case subfe: case addze: case subfze:
        case addme: case subfme: case neg: case mullw: case mulhw: case mulhwu: case divw: case divwu:
        {
            const std::string rd = R(d), ra = R(A), rb = R(B);
            auto carry = [&](const std::string& expr) {
                E("{ uint64_t t_ = " + expr + "; " + rd + " = (uint32_t)t_; ctx.xer_ca = (uint8_t)(t_ >> 32); }");
            };
            switch (op)
            {
            case add: E(rd + " = " + ra + " + " + rb + ";"); break;
            case subf: E(rd + " = " + rb + " - " + ra + ";"); break;
            case addc: carry("(uint64_t)" + ra + " + " + rb); break;
            case subfc: carry("(uint64_t)(uint32_t)~" + ra + " + " + rb + " + 1"); break;
            case adde: carry("(uint64_t)" + ra + " + " + rb + " + ctx.xer_ca"); break;
            case subfe: carry("(uint64_t)(uint32_t)~" + ra + " + " + rb + " + ctx.xer_ca"); break;
            case addze: carry("(uint64_t)" + ra + " + ctx.xer_ca"); break;
            case subfze: carry("(uint64_t)(uint32_t)~" + ra + " + ctx.xer_ca"); break;
            case addme: carry("(uint64_t)" + ra + " + ctx.xer_ca + 0xFFFFFFFFull"); break;
            case subfme: carry("(uint64_t)(uint32_t)~" + ra + " + ctx.xer_ca + 0xFFFFFFFFull"); break;
            case neg: E(rd + " = (uint32_t)(-(int32_t)" + ra + ");"); break;
            case mullw: E(rd + " = (uint32_t)((int32_t)" + ra + " * (int32_t)" + rb + ");"); break;
            case mulhw: E(rd + " = (uint32_t)(((int64_t)(int32_t)" + ra + " * (int64_t)(int32_t)" + rb + ") >> 32);"); break;
            case mulhwu: E(rd + " = (uint32_t)(((uint64_t)" + ra + " * (uint64_t)" + rb + ") >> 32);"); break;
            case divw: E(rd + " = ppc_divw(" + ra + ", " + rb + ");"); break;
            default: E(rd + " = ppc_divwu(" + ra + ", " + rb + ");"); break;
            }
            if (i.oe) E("/* OE ignored */");
            if (rcf) CrRecord(rd);
            return false;
        }
        case and_: case or_: case xor_: case nand: case nor: case eqv: case andc: case orc: case slw: case srw:
        case sraw: case srawi: case cntlzw: case extsb: case extsh:
        {
            const std::string ra = R(A), rs = R(S), rb = R(B);
            switch (op)
            {
            case or_:
                if (S == B) { E(S == A ? "PPC_NOP();" : ra + " = " + rs + ";"); break; }
                E(ra + " = " + rs + " | " + rb + ";");
                break;
            case and_: E(ra + " = " + rs + " & " + rb + ";"); break;
            case xor_: E(ra + " = " + rs + " ^ " + rb + ";"); break;
            case nand: E(ra + " = ~(" + rs + " & " + rb + ");"); break;
            case nor: E(ra + " = ~(" + rs + " | " + rb + ");"); break;
            case eqv: E(ra + " = ~(" + rs + " ^ " + rb + ");"); break;
            case andc: E(ra + " = " + rs + " & ~" + rb + ";"); break;
            case orc: E(ra + " = " + rs + " | ~" + rb + ";"); break;
            case slw: E(ra + " = (" + rb + " & 0x20) ? 0 : (" + rs + " << (" + rb + " & 31));"); break;
            case srw: E(ra + " = (" + rb + " & 0x20) ? 0 : (" + rs + " >> (" + rb + " & 31));"); break;
            case sraw: E(ra + " = ppc_sraw(ctx, " + rs + ", " + rb + ");"); break;
            case srawi:
            {
                uint32_t n = i.rb();
                if (n == 0) E(ra + " = " + rs + "; ctx.xer_ca = 0;");
                else
                    E("{ uint32_t s_ = " + rs + "; ctx.xer_ca = ((int32_t)s_ < 0) && (s_ & " + H((1u << n) - 1) + "); " + ra +
                      " = (uint32_t)((int32_t)s_ >> " + D(n) + "); }");
                break;
            }
            case cntlzw: E(ra + " = ppc_cntlzw(" + rs + ");"); break;
            case extsb: E(ra + " = (uint32_t)(int32_t)(int8_t)" + rs + ";"); break;
            default: E(ra + " = (uint32_t)(int32_t)(int16_t)" + rs + ";"); break;
            }
            if (rcf) CrRecord(ra);
            return false;
        }
        default: break;
        }

        // ------------------------------------------------------ loads / stores
        const uint32_t p = i.w >> 26;
        if ((p >= 32 && p <= 45) || (p >= 48 && p <= 55))
        {
            static const Op base[] = { lwz, lwz, lbz, lbz, stw, stw, stb, stb, lhz, lhz, lha, lha, sth, sth, illegal, illegal,
                                       lfs, lfs, lfd, lfd, stfs, stfs, stfd, stfd };
            bool upd = (p & 1) != 0;
            std::string ea = A == 0 ? H(i.simm()) : i.simm() ? R(A) + " + " + H(i.simm()) : R(A);
            return Ldst(base[p - 32], upd, d, A, ea, -1);
        }
        if (p == 31)
        {
            Op bop = illegal;
            bool upd = false;
            switch (op)
            {
            case lwzx: bop = lwz; break; case lwzux: bop = lwz; upd = true; break;
            case lbzx: bop = lbz; break; case lbzux: bop = lbz; upd = true; break;
            case lhzx: bop = lhz; break; case lhzux: bop = lhz; upd = true; break;
            case lhax: bop = lha; break; case lhaux: bop = lha; upd = true; break;
            case stwx: bop = stw; break; case stwux: bop = stw; upd = true; break;
            case stbx: bop = stb; break; case stbux: bop = stb; upd = true; break;
            case sthx: bop = sth; break; case sthux: bop = sth; upd = true; break;
            case lwbrx: case lhbrx: case stwbrx: case sthbrx: case stfiwx: bop = op; break;
            case lfsx: bop = lfs; break; case lfsux: bop = lfs; upd = true; break;
            case lfdx: bop = lfd; break; case lfdux: bop = lfd; upd = true; break;
            case stfsx: bop = stfs; break; case stfsux: bop = stfs; upd = true; break;
            case stfdx: bop = stfd; break; case stfdux: bop = stfd; upd = true; break;
            default: break;
            }
            if (bop != illegal)
            {
                std::string ea = A ? R(A) + " + " + R(B) : R(B);
                return Ldst(bop, upd, d, A, ea, (int)(A ? A : B));
            }
        }
        switch (op)
        {
        case lmw:
            E("ea = " + Ra0(A) + " + " + H(i.simm()) + ";");
            for (uint32_t k = 0, reg = d; reg < 32; k++, reg++) E(R(reg) + " = " + Ld(4, "ea + " + D(4 * k), A) + ";");
            return false;
        case stmw:
            E("ea = " + Ra0(A) + " + " + H(i.simm()) + ";");
            for (uint32_t k = 0, reg = d; reg < 32; k++, reg++) E(St(4, "ea + " + D(4 * k), R(reg), A));
            return false;
        case lswi: E("ppc_lswi(ctx, base, " + Ra0(A) + ", " + D(d) + ", " + D(i.nb()) + ");"); return false;
        case stswi: E("ppc_stswi(ctx, base, " + Ra0(A) + ", " + D(d) + ", " + D(i.nb()) + ");"); return false;
        case lswx: E("ppc_lswx(ctx, base, " + Ra0(A) + " + " + R(B) + ", " + D(d) + ");"); return false;
        case stswx: E("ppc_stswx(ctx, base, " + Ra0(A) + " + " + R(B) + ", " + D(d) + ");"); return false;
        case lwarx:
            E("ea = " + Ra0(A) + " + " + R(B) + "; ctx.reserve = 1; ctx.reserve_addr = ea; " + R(d) + " = " + Ld(4, "ea", -1) + ";");
            return false;
        case stwcx_:
            E("ea = " + Ra0(A) + " + " + R(B) + "; " + St(4, "ea", R(S), -1) +
              " ctx.cr[0] = 0; ctx.cr[1] = 0; ctx.cr[2] = 1; ctx.cr[3] = ctx.xer_so; ctx.reserve = 0;");
            return false;
        case psq_l: case psq_lu: case psq_st: case psq_stu:
        {
            bool upd = op == psq_lu || op == psq_stu;
            E("ea = " + (upd ? R(A) : Ra0(A)) + " + " + H(i.ps_d()) + ";");
            if (op == psq_l || op == psq_lu) E("ppc_psq_load(ctx, base, ea, " + D(i.ps_w()) + ", " + D(i.ps_i()) + ", " + D(d) + ");");
            else E("ppc_psq_store(ctx, base, ea, " + D(i.ps_w()) + ", " + D(i.ps_i()) + ", " + D(d) + ");");
            if (upd) E(R(A) + " = ea;");
            return false;
        }
        case psq_lx: case psq_lux: case psq_stx: case psq_stux:
        {
            bool upd = op == psq_lux || op == psq_stux;
            E("ea = " + ((A || upd) ? R(A) + " + " + R(B) : R(B)) + ";");
            if (op == psq_lx || op == psq_lux) E("ppc_psq_load(ctx, base, ea, " + D(i.psx_w()) + ", " + D(i.psx_i()) + ", " + D(d) + ");");
            else E("ppc_psq_store(ctx, base, ea, " + D(i.psx_w()) + ", " + D(i.psx_i()) + ", " + D(d) + ");");
            if (upd) E(R(A) + " = ea;");
            return false;
        }

        // ------------------------------------------------------ cache / sync
        case dcbf: case dcbst: case dcbt: case dcbtst: case icbi: case sync: case isync: case eieio:
        case tlbie: case tlbsync: case tlbia: case eciwx: case ecowx:
            E(std::string("PPC_NOP(); // ") + kOpName[(int)op]);
            return false;
        case dcbi: E("ppc_dcbi(base, " + Ra0(A) + " + " + R(B) + ");"); return false;
        case dcbz: case dcbz_l: E("ppc_dcbz(base, " + Ra0(A) + " + " + R(B) + ");"); return false;

        // ------------------------------------------------------ SPR / MSR / CR
        case mfspr:
        {
            uint32_t n = i.spr();
            if (n == 8) E(R(d) + " = ctx.lr;");
            else if (n == 9) E(R(d) + " = ctx.ctr;");
            else if (n == 1) E(R(d) + " = ppc_get_xer(ctx);");
            else if (n >= 912 && n < 920) E(R(d) + " = ctx.gqr[" + D(n - 912) + "];");
            else E(R(d) + " = ppc_mfspr(ctx, " + D(n) + ");");
            return false;
        }
        case mtspr:
        {
            uint32_t n = i.spr();
            if (n == 8) E("ctx.lr = " + R(S) + ";");
            else if (n == 9) E("ctx.ctr = " + R(S) + ";");
            else if (n == 1) E("ppc_set_xer(ctx, " + R(S) + ");");
            else if (n >= 912 && n < 920) E("ctx.gqr[" + D(n - 912) + "] = " + R(S) + ";");
            else E("ppc_mtspr(ctx, base, " + D(n) + ", " + R(S) + ");");
            return false;
        }
        case mftb: E(R(d) + " = ppc_mftb(ctx, " + D(i.spr()) + ");"); return false;
        case mfmsr: E(R(d) + " = ctx.msr;"); return false;
        case mtmsr: E("ppc_mtmsr(ctx, base, " + R(S) + ");"); return false;
        case mfsr: E(R(d) + " = ctx.sr[" + D(i.sr()) + "];"); return false;
        case mtsr: E("ctx.sr[" + D(i.sr()) + "] = " + R(S) + ";"); return false;
        case mfsrin: E(R(d) + " = ctx.sr[" + R(B) + " >> 28];"); return false;
        case mtsrin: E("ctx.sr[" + R(B) + " >> 28] = " + R(S) + ";"); return false;
        case mfcr: E(R(d) + " = ppc_get_cr(ctx);"); return false;
        case mtcrf:
            if (i.crm() == 0xFF) E("ppc_set_cr(ctx, " + R(S) + ");");
            else E("ppc_mtcrf(ctx, " + R(S) + ", " + H(i.crm()) + ");");
            return false;
        case mcrf: E("memcpy(&ctx.cr[" + D(4 * i.crfd()) + "], &ctx.cr[" + D(4 * i.crfs()) + "], 4);"); return false;
        case mcrxr:
        {
            uint32_t f = 4 * i.crfd();
            E("ctx.cr[" + D(f) + "] = ctx.xer_so; ctx.cr[" + D(f + 1) + "] = ctx.xer_ov; ctx.cr[" + D(f + 2) + "] = ctx.xer_ca; ctx.cr[" +
              D(f + 3) + "] = 0; ctx.xer_so = ctx.xer_ov = ctx.xer_ca = 0;");
            return false;
        }
        case crand: case cror: case crxor: case crnand: case crnor: case creqv: case crandc: case crorc:
        {
            uint32_t bd = i.rd(), ba = i.ra(), bb = i.rb();
            std::string ca = "ctx.cr[" + D(ba) + "]", cb = "ctx.cr[" + D(bb) + "]", ex;
            switch (op)
            {
            case crand: ex = ca + " & " + cb; break;
            case cror: ex = ca + " | " + cb; break;
            case crxor: ex = ba == bb ? "0" : ca + " ^ " + cb; break;
            case crnand: ex = "!(" + ca + " & " + cb + ")"; break;
            case crnor: ex = "!(" + ca + " | " + cb + ")"; break;
            case creqv: ex = ba == bb ? "1" : "!(" + ca + " ^ " + cb + ")"; break;
            case crandc: ex = ca + " & !" + cb; break;
            default: ex = ca + " | !" + cb; break;
            }
            E("ctx.cr[" + D(bd) + "] = (uint8_t)(" + ex + ");");
            return false;
        }
        case tw: case twi:
            E("ppc_trap(ctx, base, " + H(a) + ", " + D(i.to()) + ", " + R(A) + ", " + (op == tw ? R(B) : H(i.simm())) + ");");
            return false;
        default: break;
        }

        // ------------------------------------------------------ floating point
        if (p == 59 || p == 63) return Fpu(a, i);
        if (p == 4) return Paired(a, i);
        E("ppc_illegal(ctx, base, " + H(a) + ", " + H(i.w) + ");");
        return false;
    }

    bool Ldst(Op op, bool upd, uint32_t d, uint32_t A, const std::string& ea, int idxBase)
    {
        using enum Op;
        int breg = idxBase < 0 ? (int)A : idxBase;
        if (upd && A == 0) breg = -1;
        E("ea = " + ea + ";");
        const std::string rd = R(d), fd = D(d);
        switch (op)
        {
        case lwz: E(rd + " = " + Ld(4, "ea", breg) + ";"); break;
        case lhz: E(rd + " = " + Ld(2, "ea", breg) + ";"); break;
        case lha: E(rd + " = " + Ld(2, "ea", breg, true) + ";"); break;
        case lbz: E(rd + " = " + Ld(1, "ea", breg) + ";"); break;
        case stw: E(St(4, "ea", rd, breg)); break;
        case sth: E(St(2, "ea", rd, breg)); break;
        case stb: E(St(1, "ea", rd, breg)); break;
        case lwbrx: E(rd + " = ppc_bswap32(" + Ld(4, "ea", breg) + ");"); break;
        case lhbrx: E(rd + " = ppc_bswap16((uint16_t)" + Ld(2, "ea", breg) + ");"); break;
        case stwbrx: E(St(4, "ea", "ppc_bswap32(" + rd + ")", breg)); break;
        case sthbrx: E(St(2, "ea", "ppc_bswap16((uint16_t)" + rd + ")", breg)); break;
        case lfs: E("{ double v_ = (double)ldf32(base, ea); ctx.f[" + fd + "].f64 = v_; ctx.f[" + fd + "].ps1 = v_; }"); break;
        case lfd: E("ctx.f[" + fd + "].u64 = ld64(base, ea);"); break;
        case stfs: E("stf32(base, ea, (float)ctx.f[" + fd + "].f64);"); break;
        case stfd: E("st64(base, ea, ctx.f[" + fd + "].u64);"); break;
        case stfiwx: E("st32(base, ea, (uint32_t)ctx.f[" + fd + "].u64);"); break;
        default: ok = false; break;
        }
        if (upd) E(R(A) + " = ea;");
        return false;
    }

    bool Fpu(uint32_t a, const Insn& i)
    {
        using enum Op;
        const Op op = i.op;
        const uint32_t d = i.rd(), A = i.ra(), B = i.rb(), C = i.rcf();
        const std::string fd = D(d);
        auto set1 = [&](const std::string& ex) { E("{ double v_ = " + ex + "; ctx.f[" + fd + "].f64 = v_; ctx.f[" + fd + "].ps1 = v_; }"); };
        std::string ex;
        bool single = false;
        switch (op)
        {
        case fadds: single = true; [[fallthrough]];
        case fadd: ex = F(A) + " + " + F(B); break;
        case fsubs: single = true; [[fallthrough]];
        case fsub: ex = F(A) + " - " + F(B); break;
        case fmuls: single = true; [[fallthrough]];
        case fmul: ex = F(A) + " * " + F(C); break;
        case fdivs: single = true; [[fallthrough]];
        case fdiv: ex = F(A) + " / " + F(B); break;
        case fmadds: single = true; [[fallthrough]];
        case fmadd: ex = F(A) + " * " + F(C) + " + " + F(B); break;
        case fmsubs: single = true; [[fallthrough]];
        case fmsub: ex = F(A) + " * " + F(C) + " - " + F(B); break;
        case fnmadds: single = true; [[fallthrough]];
        case fnmadd: ex = "-(" + F(A) + " * " + F(C) + " + " + F(B) + ")"; break;
        case fnmsubs: single = true; [[fallthrough]];
        case fnmsub: ex = "-(" + F(A) + " * " + F(C) + " - " + F(B) + ")"; break;
        case fsqrts: single = true; [[fallthrough]];
        case fsqrt: ex = "sqrt(" + F(B) + ")"; break;
        default: break;
        }
        if (!ex.empty())
        {
            if (single) set1("(double)(float)(" + ex + ")");
            else E(F(d) + " = " + ex + ";");
        }
        else
            switch (op)
            {
            case fres: set1("ppc_fres(" + F(B) + ")"); break;
            case frsqrte: E(F(d) + " = ppc_frsqrte(" + F(B) + ");"); break;
            case fsel: E(F(d) + " = (" + F(A) + " >= 0.0) ? " + F(C) + " : " + F(B) + ";"); break;
            case fcmpu: case fcmpo: E("PPC_FCMP(" + D(i.crfd()) + ", " + F(A) + ", " + F(B) + ");"); return false;
            case frsp: set1("(double)(float)" + F(B)); break;
            case fctiw: E("ctx.f[" + fd + "].u64 = ppc_fctiw(ctx, " + F(B) + ");"); break;
            case fctiwz: E("ctx.f[" + fd + "].u64 = ppc_fctiwz(" + F(B) + ");"); break;
            case fmr: E("ctx.f[" + fd + "].u64 = ctx.f[" + D(B) + "].u64;"); break;
            case fneg: E("ctx.f[" + fd + "].u64 = ctx.f[" + D(B) + "].u64 ^ 0x8000000000000000ull;"); break;
            case fabs: E("ctx.f[" + fd + "].u64 = ctx.f[" + D(B) + "].u64 & 0x7FFFFFFFFFFFFFFFull;"); break;
            case fnabs: E("ctx.f[" + fd + "].u64 = ctx.f[" + D(B) + "].u64 | 0x8000000000000000ull;"); break;
            case mffs: E("ctx.f[" + fd + "].u64 = 0xFFF8000000000000ull | ctx.fpscr;"); break;
            case mtfsf: E("ppc_mtfsf(ctx, " + H(i.fm()) + ", (uint32_t)ctx.f[" + D(B) + "].u64);"); break;
            case mtfsb0: E("ctx.fpscr &= ~(0x80000000u >> " + fd + ");"); break;
            case mtfsb1: E("ctx.fpscr |= (0x80000000u >> " + fd + ");"); break;
            case mtfsfi:
            {
                std::string imm = D((i.w >> 12) & 15), sh = D(28 - 4 * (int)i.crfd());
                E("ctx.fpscr = (ctx.fpscr & ~(0xFu << " + sh + ")) | (" + imm + "u << " + sh + ");");
                break;
            }
            case mcrfs:
            {
                uint32_t df = i.crfd();
                std::string sh = D(28 - 4 * (int)i.crfs());
                E("{ uint32_t v_ = (ctx.fpscr >> " + sh + ") & 0xF; ctx.cr[" + D(4 * df) + "] = (v_ >> 3) & 1; ctx.cr[" + D(4 * df + 1) +
                  "] = (v_ >> 2) & 1; ctx.cr[" + D(4 * df + 2) + "] = (v_ >> 1) & 1; ctx.cr[" + D(4 * df + 3) + "] = v_ & 1; }");
                return false;
            }
            default: E("ppc_illegal(ctx, base, " + H(a) + ", " + H(i.w) + ");"); return false;
            }
        if (i.rc) E("PPC_CR1();");
        return false;
    }

    bool Paired(uint32_t a, const Insn& i)
    {
        using enum Op;
        const Op op = i.op;
        const uint32_t d = i.rd(), A = i.ra(), B = i.rb(), C = i.rcf();
        const std::string a0 = "ctx.f[" + D(A) + "].f64", a1 = "ctx.f[" + D(A) + "].ps1";
        const std::string b0 = "ctx.f[" + D(B) + "].f64", b1 = "ctx.f[" + D(B) + "].ps1";
        const std::string c0 = "ctx.f[" + D(C) + "].f64", c1 = "ctx.f[" + D(C) + "].ps1";
        const std::string fd = D(d);
        auto setps = [&](const std::string& x0, const std::string& x1, bool rnd = true) {
            if (rnd)
                E("{ double p0_ = (double)(float)(" + x0 + "); double p1_ = (double)(float)(" + x1 + "); ctx.f[" + fd + "].f64 = p0_; ctx.f[" + fd +
                  "].ps1 = p1_; }");
            else
                E("{ double p0_ = " + x0 + "; double p1_ = " + x1 + "; ctx.f[" + fd + "].f64 = p0_; ctx.f[" + fd + "].ps1 = p1_; }");
        };
        switch (op)
        {
        case ps_add: setps(a0 + " + " + b0, a1 + " + " + b1); break;
        case ps_sub: setps(a0 + " - " + b0, a1 + " - " + b1); break;
        case ps_mul: setps(a0 + " * " + c0, a1 + " * " + c1); break;
        case ps_div: setps(a0 + " / " + b0, a1 + " / " + b1); break;
        case ps_madd: setps(a0 + " * " + c0 + " + " + b0, a1 + " * " + c1 + " + " + b1); break;
        case ps_msub: setps(a0 + " * " + c0 + " - " + b0, a1 + " * " + c1 + " - " + b1); break;
        case ps_nmadd: setps("-(" + a0 + " * " + c0 + " + " + b0 + ")", "-(" + a1 + " * " + c1 + " + " + b1 + ")"); break;
        case ps_nmsub: setps("-(" + a0 + " * " + c0 + " - " + b0 + ")", "-(" + a1 + " * " + c1 + " - " + b1 + ")"); break;
        case ps_muls0: setps(a0 + " * " + c0, a1 + " * " + c0); break;
        case ps_muls1: setps(a0 + " * " + c1, a1 + " * " + c1); break;
        case ps_madds0: setps(a0 + " * " + c0 + " + " + b0, a1 + " * " + c0 + " + " + b1); break;
        case ps_madds1: setps(a0 + " * " + c1 + " + " + b0, a1 + " * " + c1 + " + " + b1); break;
        case ps_sum0: setps(a0 + " + " + b1, c1); break;
        case ps_sum1: setps(c0, a0 + " + " + b1); break;
        case ps_sel: setps("(" + a0 + " >= 0.0) ? " + c0 + " : " + b0, "(" + a1 + " >= 0.0) ? " + c1 + " : " + b1, false); break;
        case ps_res: setps("ppc_fres(" + b0 + ")", "ppc_fres(" + b1 + ")", false); break;
        case ps_rsqrte: setps("(double)(float)ppc_frsqrte(" + b0 + ")", "(double)(float)ppc_frsqrte(" + b1 + ")", false); break;
        case ps_mr: setps(b0, b1, false); break;
        case ps_neg: setps("-" + b0, "-" + b1, false); break;
        case ps_abs: setps("fabs(" + b0 + ")", "fabs(" + b1 + ")", false); break;
        case ps_nabs: setps("-fabs(" + b0 + ")", "-fabs(" + b1 + ")", false); break;
        case ps_merge00: setps(a0, b0, false); break;
        case ps_merge01: setps(a0, b1, false); break;
        case ps_merge10: setps(a1, b0, false); break;
        case ps_merge11: setps(a1, b1, false); break;
        case ps_cmpu0: case ps_cmpo0: E("PPC_FCMP(" + D(i.crfd()) + ", " + a0 + ", " + b0 + ");"); return false;
        case ps_cmpu1: case ps_cmpo1: E("PPC_FCMP(" + D(i.crfd()) + ", " + a1 + ", " + b1 + ");"); return false;
        default: E("ppc_illegal(ctx, base, " + H(a) + ", " + H(i.w) + ");"); return false;
        }
        if (i.rc) E("PPC_CR1();");
        return false;
    }
};
}   // namespace

bool Recompile(const RecompInput& in, std::vector<RecompFile>& files, std::string& error)
{
    Recompiler rc(in);
    if (!rc.dol.Load(in.dol, in.dolSize))
    {
        error = "main.dol is not a valid DOL file";
        return false;
    }
    rc.funcs.reserve(in.funcCount);
    rc.lo = 0xFFFFFFFF;
    for (size_t k = 0; k < in.funcCount; k++)
    {
        Func f{ in.funcs[2 * k], in.funcs[2 * k] + in.funcs[2 * k + 1] };
        rc.funcs.push_back(f);
        rc.lo = std::min(rc.lo, f.start);
        rc.hi = std::max(rc.hi, f.start + 4);
    }
    rc.isStart.assign((rc.hi - rc.lo) / 4 + 1, 0);
    for (const Func& f : rc.funcs) rc.isStart[(f.start - rc.lo) >> 2] = 1;
    for (const uint32_t* j = in.jumpTables; j && *j;)
    {
        uint32_t addr = j[0], n = j[1];
        rc.jt[addr].assign(j + 2, j + 2 + n);
        j += 2 + n;
    }
    // overrides: address -> name, later names (sorted) winning as in recomp.py
    std::vector<const RecompInput::Addr*> ovr;
    for (const auto& a : in.addrs)
        if (a.overridden) ovr.push_back(&a);
    std::sort(ovr.begin(), ovr.end(), [](auto* x, auto* y) { return x->name < y->name; });
    for (auto* a : ovr)
    {
        if (!rc.IsFunc(a->addr))
        {
            error = in.gameId + ": override " + a->name + " (" + Hex8(a->addr) + ") is not a function start";
            return false;
        }
        rc.overrides[a->addr] = a->name;
    }
    for (const auto& a : in.addrs)
        if (a.name == "GuestSetjmp") { rc.setjmp = a.addr; rc.haveSetjmp = true; }

    const std::string& ns = in.ns;
    files.clear();
    std::string chunk;
    size_t count = 0;
    int idx = 0;
    auto flush = [&] {
        if (chunk.empty()) return;
        files.push_back({ "ppc_recomp." + D(idx) + ".cpp",
                          "#include \"ppc_recomp_shared.h\"\n\nnamespace " + ns + " {\n\n" + chunk + "}   // namespace " + ns + "\n" });
        chunk.clear();
        count = 0;
        idx++;
    };
    for (const Func& f : rc.funcs)
    {
        FuncGen g(rc, f);
        chunk += g.Gen(rc.overrides.count(f.start) != 0);
        if (!g.ok)
        {
            error = "main.dol does not match the function table (function " + Hex8(f.start) + ")";
            return false;
        }
        chunk += '\n';
        count += (f.end - f.start) / 4;
        if (count >= 6000) flush();
    }
    flush();

    std::string hdr = "#pragma once\n// " + in.regionName + " release (" + in.gameId + ")\n#include \"ppc_context.h\"\n\n";
    for (auto& [a, n] : rc.overrides) hdr += "PPC_EXTERN_FUNC(ovr_" + n + ");\n";
    hdr += "\nnamespace " + ns + " {\n";
    for (const Func& f : rc.funcs)
    {
        auto it = rc.overrides.find(f.start);
        if (it != rc.overrides.end())
            hdr += "PPC_GEN_FUNC(fn_" + Hex8(f.start) + "_impl); PPC_FORCEINLINE PPC_GEN_FUNC(fn_" + Hex8(f.start) + ") { ovr_" + it->second +
                   "(ctx, base); }\n";
        else
            hdr += "PPC_GEN_FUNC(fn_" + Hex8(f.start) + ");\n";
    }
    hdr += "}   // namespace " + ns + "\n";
    files.push_back({ "ppc_recomp_shared.h", std::move(hdr) });

    std::string m = "#include \"ppc_recomp_shared.h\"\n\nnamespace " + ns + " {\n\nstatic const PPCFuncMapping FuncMappings[] = {\n";
    for (const Func& f : rc.funcs) m += "\t{ 0x" + Hex8(f.start) + ", fn_" + Hex8(f.start) + " },\n";
    m += "\t{ 0, nullptr }\n};\n\n";
    m += "// recompiled originals of the functions the runtime overrides, in runtime/game_addrs.inc order\n";
    m += "static const PPCFunc Originals[] = {\n";
    for (const auto& a : in.addrs)
        m += rc.overrides.count(a.addr) ? "\tfn_" + Hex8(a.addr) + "_impl,   // " + a.name + "\n" : "\tnullptr,   // " + a.name + "\n";
    m += "};\n\n";
    m += "// last three: the HOME menu module recompiled at its boot-time link address (tools/rso.py),\n"
         "// text begin, end and FNV-1a hash; used only once the module in memory matches\n"
         "extern const PPCRegionCode Code = { \"" + in.gameId + "\", FuncMappings, Originals, " + D(in.addrs.size()) + ", 0, 0, 0 };\n\n"
         "}   // namespace " + ns + "\n";
    files.push_back({ "ppc_func_mapping.cpp", std::move(m) });

    // the module's ovr_NAME: forwarders to the runtime's functions (PPCRuntimeApi::overrides)
    std::string o = "// The game module's overrides: each ovr_NAME forwards to the runtime's function.\n"
                    "#include \"ppc_recomp_shared.h\"\n\nnamespace " + ns + " { extern const PPCRegionCode Code; }\n\n"
                    "static PPCFunc s_ovr[" + D(std::max<size_t>(rc.overrides.size(), 1)) + "];\n\n";
    std::string bind;
    int k = 0;
    for (auto& [a, n] : rc.overrides)
    {
        size_t gi = 0;
        for (size_t q = 0; q < in.addrs.size(); q++)
            if (in.addrs[q].name == n) gi = q;
        o += "PPC_FUNC(ovr_" + n + ") { s_ovr[" + D(k) + "](ctx, base); }\n";
        bind += "\tif (!(s_ovr[" + D(k) + "] = overrides[" + D(gi) + "])) return false;   // " + n + "\n";
        k++;
    }
    o += "\nbool ppc_module_bind_overrides(const PPCFunc* overrides)\n{\n" + bind + "\treturn true;\n}\n\n"
         "const PPCRegionCode& ppc_module_code() { return " + ns + "::Code; }\n";
    files.push_back({ "ppc_module_ovr.cpp", std::move(o) });
    return true;
}
