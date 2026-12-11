// Builds and loads the game module (module.h). The build has these steps:
//  1. Recompile main.dol (recompiler.cpp).
//  2. Write the sources and the support files to module/build/.
//  3. Compile the sources with the bundled clang. The largest files are first. The number of
//     compilers depends on the CPU threads and the free memory (process.h).
//  4. Link the objects with lld into module/<id>.dll (.so on Linux).
//  5. Delete the sources.
#include "module.h"
#include "process.h"
#include "recompiler.h"
#include "../cpu/ppc_module_abi.h"
#include "../game_addrs.h"
#include "../kernel/host.h"
#include "../kernel/sha1.h"
#include "../log.h"
#include "../region.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <format>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

// the support files the module is compiled with, and a hash of the recompiler's own
// source and function table (bkr_module_sources.cpp, made by tools/embed_module.cmake)
struct EmbeddedFile { const char* name; const unsigned char* data; size_t size; };
extern const EmbeddedFile g_moduleSources[];
extern const char g_recompilerHash[];

extern "C" void ppc_setjmp_register(uint32_t guestBuf, PPCHostJmp* host);
extern "C" void ppc_longjmp_landed(PPCContext& ctx);
void* Module_HostSetjmp();   // module_setjmp.cpp

namespace
{
#include "functions_r6qe69.inc"
#include "functions_r5xp69.inc"
#include "functions_r5xj13.inc"

struct FuncTable { const char* gameId; const uint32_t* funcs; size_t count; const uint32_t* jumpTables; };
const FuncTable kTables[] = {
    { "R6QE69", kFuncsR6QE69, std::size(kFuncsR6QE69) / 2, kJumpTablesR6QE69 },
    { "R5XP69", kFuncsR5XP69, std::size(kFuncsR5XP69) / 2, kJumpTablesR5XP69 },
    { "R5XJ13", kFuncsR5XJ13, std::size(kFuncsR5XJ13) / 2, kJumpTablesR5XJ13 },
};

const char* const kAddrNames[] = {
#define GAME_ADDR(name, kind, ...) #name,
#include "game_addrs.inc"
#undef GAME_ADDR
};

// Compile and link flags. The same code the development build compiles with clang-cl /O2
// (optimized, no strict aliasing, no exceptions or stack cookies), for the baseline CPU:
// nothing tuned to the PC that builds it, so a module copied to another PC still runs.
const char* const kCompileFlags[] = {
#if defined(_WIN32)
    "--target=x86_64-pc-windows-msvc",
#elif defined(__aarch64__)
    // x86-64 code has no fused multiply-add and char is signed there: keep both the same
    "--target=aarch64-unknown-linux-gnu", "-fPIC", "-fvisibility=hidden", "-ffp-contract=off", "-fsigned-char",
#else
    "--target=x86_64-unknown-linux-gnu", "-fPIC", "-fvisibility=hidden",
#endif
    "-std=c++20", "-O2", "-DPPC_MODULE", "-ffreestanding", "-nostdinc", "-fno-exceptions", "-fno-rtti",
    "-fno-threadsafe-statics", "-fno-math-errno", "-fno-strict-aliasing", "-fno-stack-protector", "-funwind-tables",
    "-ffunction-sections", "-Wno-unused-label", "-Wno-unused-variable"
};
#ifdef _WIN32
const char* const kLinkFlags[] = { "/dll", "/noentry", "/nodefaultlib", "/machine:x64", "/opt:ref", "/incremental:no" };
constexpr const char* kClangName = "clang.exe";
constexpr const char* kLinkerName = "lld-link.exe";
constexpr const char* kModuleExt = ".dll";
#else
// -z defs: an unresolved symbol is a link error, not a failure when the game starts
const char* const kLinkFlags[] = { "-shared", "-nostdlib", "--gc-sections", "--eh-frame-hdr", "-z", "defs", "-z", "noexecstack" };
constexpr const char* kClangName = "clang";
constexpr const char* kLinkerName = "ld.lld";
constexpr const char* kModuleExt = ".so";
#endif

fs::path ModuleDir(const fs::path& root) { return root / "module"; }
fs::path DllPath(const fs::path& root) { return ModuleDir(root) / (std::string(Region_Current().gameId) + kModuleExt); }
fs::path KeyPath(const fs::path& root) { return ModuleDir(root) / (std::string(Region_Current().gameId) + ".key"); }

const FuncTable* TableFor(const std::string& gameId)
{
    for (const FuncTable& t : kTables)
        if (gameId == t.gameId) return &t;
    return nullptr;
}

bool ReadFile(const fs::path& p, std::vector<uint8_t>& out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

bool WriteFile(const fs::path& p, const void* data, size_t n)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write((const char*)data, (std::streamsize)n);
    return (bool)f;
}

fs::path DolPath(const fs::path& dataDir) { return dataDir / "sys" / "main.dol"; }

bool MakeInput(const fs::path& dataDir, std::vector<uint8_t>& dol, RecompInput& in, std::string& error)
{
    const GameRelease& rel = Region_Current();
    const FuncTable* t = TableFor(rel.gameId);
    if (!t)
    {
        error = std::format("this version has no function table for {}", rel.gameId);
        return false;
    }
    if (!ReadFile(DolPath(dataDir), dol))
    {
        error = "cannot read " + DolPath(dataDir).string();
        return false;
    }
    in.gameId = rel.gameId;
    in.regionName = rel.name;
    in.ns = in.gameId;
    std::transform(in.ns.begin(), in.ns.end(), in.ns.begin(), [](char c) { return (char)tolower(c); });
    in.dol = dol.data();
    in.dolSize = dol.size();
    in.funcs = t->funcs;
    in.funcCount = t->count;
    in.jumpTables = t->jumpTables;
    for (uint32_t k = 0; k < (uint32_t)GA::Count; k++)
        in.addrs.push_back({ kAddrNames[k], g_gameAddrs[k], g_ppcOverrides[k] != nullptr });
    return true;
}

// Everything the module depends on: if any of it changes, the module is rebuilt.
std::string ComputeKey(const std::vector<uint8_t>& dol, const RecompInput& in, const fs::path& clang)
{
    Sha1 h;
    auto add = [&](const void* p, size_t n) { h.Update(p, n); h.Update("\0", 1); };
    auto adds = [&](const std::string& s) { add(s.data(), s.size()); };
    adds(std::format("abi {} api {}", kPPCModuleAbi, sizeof(PPCRuntimeApi)));
    adds(g_recompilerHash);
    for (const EmbeddedFile* f = g_moduleSources; f->name; f++) { adds(f->name); add(f->data, f->size); }
    for (const char* f : kCompileFlags) adds(f);
    for (const char* f : kLinkFlags) adds(f);
    std::error_code ec;
    adds(std::format("clang {}", fs::file_size(clang, ec)));
    add(dol.data(), dol.size());
    for (const auto& a : in.addrs) adds(std::format("{} {:08X} {}", a.name, a.addr, a.overridden));
    uint8_t d[20];
    h.Final(d);
    std::string s;
    for (uint8_t b : d) s += std::format("{:02x}", b);
    return s;
}

// The bundled LLVM (llvm/bin next to the exe), or BKR_LLVM_DIR for development.
fs::path FindTool(const char* exe)
{
    std::vector<fs::path> dirs;
    if (const char* e = getenv("BKR_LLVM_DIR")) dirs.push_back(e);
    dirs.push_back(Host_ExePath().parent_path() / "llvm" / "bin");
    for (const fs::path& d : dirs)
    {
        std::error_code ec;
        if (fs::exists(d / exe, ec)) return d / exe;
    }
    return {};
}

std::string Tail(const fs::path& log, size_t max = 1500)
{
    std::vector<uint8_t> b;
    ReadFile(log, b);
    std::string s(b.begin(), b.end());
    return s.size() > max ? "..." + s.substr(s.size() - max) : s;
}
}   // namespace

bool Module_UpToDate(const fs::path& root, const fs::path& dataDir, std::string& why)
{
    std::error_code ec;
    if (!fs::exists(DllPath(root), ec)) { why = "not built yet"; return false; }
    std::vector<uint8_t> dol, key;
    RecompInput in;
    std::string error;
    if (!MakeInput(dataDir, dol, in, error)) { why = error; return false; }
    if (!ReadFile(KeyPath(root), key)) { why = "no build record"; return false; }
    if (std::string(key.begin(), key.end()) != ComputeKey(dol, in, FindTool(kClangName)))
    {
        why = "built by a different version of the game or from a different main.dol";
        return false;
    }
    return true;
}

bool Module_DumpSources(const fs::path& dataDir, const fs::path& outDir, std::string& error)
{
    std::vector<uint8_t> dol;
    RecompInput in;
    if (!MakeInput(dataDir, dol, in, error)) return false;
    std::vector<RecompFile> files;
    uint64_t t0 = Host_Counter();
    if (!Recompile(in, files, error)) return false;
    LOG_INFO("recompiled main.dol: {} files in {:.2f} s", files.size(), (double)(Host_Counter() - t0) / Host_CounterFreq());
    fs::create_directories(outDir);
    for (const RecompFile& f : files)
        if (!WriteFile(outDir / f.name, f.text.data(), f.text.size()))
        {
            error = "cannot write " + (outDir / f.name).string();
            return false;
        }
    return true;
}

bool Module_Build(const fs::path& root, const fs::path& dataDir, ModuleProgress& progress, std::string& error)
{
    uint64_t t0 = Host_Counter();
    auto secs = [&] { return (double)(Host_Counter() - t0) / Host_CounterFreq(); };
    const fs::path clang = FindTool(kClangName), lld = FindTool(kLinkerName);
    if (clang.empty() || lld.empty())
    {
#ifdef _WIN32
        error = "The compiler that comes with the game is missing (llvm\\bin\\clang.exe and lld-link.exe next to "
                "MyRecompAgents.exe). Extract the whole zip again, keeping all its folders together.";
#else
        error = "The compiler that comes with the game is missing (llvm/bin/clang and ld.lld next to MyRecompAgents). "
                "Extract the whole archive again, keeping all its folders together.";
#endif
        return false;
    }
    progress.SetStage("Preparing the game code...");
    std::vector<uint8_t> dol;
    RecompInput in;
    if (!MakeInput(dataDir, dol, in, error)) return false;
    std::vector<RecompFile> files;
    if (!Recompile(in, files, error)) return false;
    const std::string key = ComputeKey(dol, in, clang);
    LOG_INFO("module: recompiled main.dol into {} files in {:.1f} s", files.size(), secs());

    const fs::path dir = ModuleDir(root), work = dir / "build";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);
    if (ec)
    {
        error = "Cannot create " + work.string() + " (" + ec.message() + "). Move the MyRecompAgents folder to a place you own, "
                "such as Documents or Desktop, and start it again.";
        return false;
    }
    std::vector<std::pair<std::string, size_t>> sources;   // name, size
    for (const EmbeddedFile* f = g_moduleSources; f->name; f++)
    {
        if (!WriteFile(work / f->name, f->data, f->size)) { error = "cannot write " + (work / f->name).string(); return false; }
        if (fs::path(f->name).extension() == ".cpp") sources.push_back({ f->name, f->size });
    }
    for (const RecompFile& f : files)
    {
        if (!WriteFile(work / f.name, f.text.data(), f.text.size()))
        {
            error = "Cannot write the game code to " + work.string() + ". Check that the drive has about 1 GB free.";
            return false;
        }
        if (fs::path(f.name).extension() == ".cpp") sources.push_back({ f.name, f.text.size() });
    }
    files.clear();
    files.shrink_to_fit();
    std::stable_sort(sources.begin(), sources.end(), [](auto& a, auto& b) { return a.second > b.second; });   // largest first

    const int jobs = ToolRunner::JobCount();
    progress.total = (int)sources.size() + 1;
    progress.done = 0;
    progress.SetStage("Building the game for your PC...");
    LOG_INFO("module: compiling {} sources with {} at a time ({})", sources.size(), jobs, clang.string());
    ToolRunner tools;   // stops what still runs when this function returns
    std::string why;
    auto fail = [&](const std::string& msg) {
        tools.StopAll();
        error = msg;
        return false;
    };
    size_t next = 0;
    while (next < sources.size() || tools.Running() > 0)
    {
        if (progress.cancel) return fail("canceled");
        while (next < sources.size() && (int)tools.Running() < jobs)
        {
            const std::string& name = sources[next++].first;
            std::vector<std::string> args(std::begin(kCompileFlags), std::end(kCompileFlags));
            args.push_back("-I" + PathArg(work));
            args.push_back("-c");
            args.push_back(PathArg(work / name));
            args.push_back("-o");
            args.push_back(PathArg(work / (name + ".obj")));
            if (!tools.Start(clang, args, work / (name + ".log"), name, why))
                return fail(std::format("Cannot start the compiler ({}).", why));
        }
        ToolRunner::Result r;
        ToolRunner::Wait w = tools.WaitAny(200, r, why);
        if (w == ToolRunner::Wait::Timeout) continue;
        if (w == ToolRunner::Wait::Failed) return fail(std::format("waiting for the compiler failed ({})", why));
        if (r.exitCode != 0)
        {
            LOG_ERROR("module: compiling {} failed ({}):\n{}", r.name, r.exitCode, Tail(r.log));
            return fail(std::format("Compiling the game code failed ({}, exit code {}). Details are in MyRecompAgents.log.", r.name,
                                    r.exitCode));
        }
        progress.done++;
    }
    LOG_INFO("module: compiled in {:.1f} s", secs());

    progress.SetStage("Linking the game...");
    const fs::path tmp = dir / (std::string(Region_Current().gameId) + ".tmp" + kModuleExt);
    std::vector<std::string> args(std::begin(kLinkFlags), std::end(kLinkFlags));
#ifdef _WIN32
    args.push_back("/out:" + PathArg(tmp));
    args.push_back("/implib:" + PathArg(work / "module.lib"));
#else
    args.push_back("-o");
    args.push_back(PathArg(tmp));
#endif
    for (auto& [name, size] : sources) args.push_back(PathArg(work / (name + ".obj")));
    // the object list as a response file: the command line would be too long
    const std::string rsp = ResponseFile(args);
    if (!WriteFile(work / "link.rsp", rsp.data(), rsp.size())) return fail("cannot write " + (work / "link.rsp").string());
    if (!tools.Start(lld, { "@" + PathArg(work / "link.rsp") }, work / "link.log", "link", why))
        return fail(std::format("Cannot start the linker ({}).", why));
    ToolRunner::Result linked;
    for (;;)
    {
        ToolRunner::Wait w = tools.WaitAny(200, linked, why);
        if (w == ToolRunner::Wait::Finished) break;
        if (w == ToolRunner::Wait::Failed) return fail(std::format("waiting for the linker failed ({})", why));
        if (progress.cancel) return fail("canceled");
    }
    if (linked.exitCode != 0)
    {
        LOG_ERROR("module: linking failed ({}):\n{}", linked.exitCode, Tail(linked.log));
        error = std::format("Linking the game code failed (exit code {}). Details are in MyRecompAgents.log.", linked.exitCode);
        return false;
    }
    // Other programs can lock a new DLL for some seconds, for example a virus scanner or a game
    // process that is about to exit. Try again for a maximum of 15 s.
    for (int tries = 0;; tries++)
    {
        ec.clear();
        fs::remove(DllPath(root), ec);
        fs::rename(tmp, DllPath(root), ec);
        if (!ec || tries >= 60) break;
        if (tries == 0) LOG_WARN("module: {} is in use ({}); retrying", DllPath(root).string(), ec.message());
        Host_SleepMs(250);
    }
    if (ec)
    {
        error = "cannot replace " + DllPath(root).string() + " (" + ec.message() + "). Close other copies of the game and try again.";
        std::error_code ec2;
        fs::remove(tmp, ec2);
        if (!getenv("BKR_KEEP_MODULE_SOURCES")) fs::remove_all(work, ec2);   // no generated sources left behind
        return false;
    }
    if (!WriteFile(KeyPath(root), key.data(), key.size()))
    {
        error = "cannot write " + KeyPath(root).string();
        return false;
    }
    progress.done = progress.total.load();
    // the sources are the game's code in another form: they are not kept (BKR_KEEP_MODULE_SOURCES=1 keeps them)
    if (!getenv("BKR_KEEP_MODULE_SOURCES")) fs::remove_all(work, ec);
    LOG_INFO("module: built {} in {:.1f} s ({} compilers at once)", DllPath(root).string(), secs(), jobs);
    return true;
}

const PPCRegionCode* Module_Load(const fs::path& root, std::string& error)
{
    static PPCRuntimeApi api;   // the module keeps a pointer to it
    api = {};
    api.abi = kPPCModuleAbi;
    api.size = sizeof(PPCRuntimeApi);
    api.irqPending = &g_ppcIrqPending;
    api.overrides = g_ppcOverrides;
    api.call_indirect = ppc_call_indirect;
    api.check_irq = ppc_check_irq;
    api.mmio_read8 = mmio_read8;
    api.mmio_read16 = mmio_read16;
    api.mmio_read32 = mmio_read32;
    api.mmio_write8 = mmio_write8;
    api.mmio_write16 = mmio_write16;
    api.mmio_write32 = mmio_write32;
    api.mfspr = ppc_mfspr;
    api.mtspr = ppc_mtspr;
    api.mftb = ppc_mftb;
    api.mtmsr = ppc_mtmsr;
    api.sc = ppc_sc;
    api.rfi = ppc_rfi;
    api.trap = ppc_trap;
    api.illegal = ppc_illegal;
    api.lswi = ppc_lswi;
    api.stswi = ppc_stswi;
    api.lswx = ppc_lswx;
    api.stswx = ppc_stswx;
    api.fres = ppc_fres;
    api.frsqrte = ppc_frsqrte;
    api.setjmp_register = ppc_setjmp_register;
    api.longjmp_landed = ppc_longjmp_landed;
    api.host_setjmp = (int (*)(void*, void*))Module_HostSetjmp();
    api.floor = [](double v) { return std::floor(v); };
    api.ceil = [](double v) { return std::ceil(v); };
    api.trunc = [](double v) { return std::trunc(v); };
    api.nearbyint = [](double v) { return std::nearbyint(v); };
    api.fma = [](double a, double b, double c) { return std::fma(a, b, c); };

    const fs::path path = DllPath(root);
#ifdef _WIN32
    HMODULE h = LoadLibraryExW(path.wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h)
    {
        error = std::format("cannot load {} (error {})", path.string(), GetLastError());
        return nullptr;
    }
    auto init = (PPCModuleInitFn)GetProcAddress(h, PPC_MODULE_INIT_SYMBOL);
#else
    void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h)
    {
        const char* e = dlerror();
        error = std::format("cannot load {} ({})", path.string(), e ? e : "unknown error");
        return nullptr;
    }
    auto init = (PPCModuleInitFn)dlsym(h, PPC_MODULE_INIT_SYMBOL);
#endif
    if (!init)
    {
        error = path.string() + " is not a game module";
        return nullptr;
    }
    const PPCRegionCode* code = init(&api);
    if (!code)
    {
        error = path.string() + " was built for a different version of the game";
        return nullptr;
    }
    LOG_INFO("module: loaded {}", path.string());
    return code;
}
