// Builds and loads the game module (module.h). The build has these steps:
//  1. Recompile main.dol (recompiler.cpp).
//  2. Write the sources and the support files to module/build/.
//  3. Compile the sources with the bundled clang. The largest files are first. The number of
//     compilers depends on the CPU threads and the free memory (process.h).
//  4. Link the objects with lld into module/<id>.dll (.so on Linux).
//  5. Delete the sources.
// The same steps build the module of the Android version on a PC (target "android-arm64"). The
// phone cannot compile: it imports that module from a .mrmodule file.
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
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <format>
#include <span>
#include <sstream>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif
#ifdef __ANDROID__
#include "../ui/i18n.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#endif

namespace fs = std::filesystem;

// the support files the module is compiled with, and two hashes of the recompiler's own
// source and function tables: of the files as they are, and of the files with LF line ends
// (bkr_module_sources.cpp, made by tools/embed_module.cmake)
struct EmbeddedFile { const char* name; const unsigned char* data; size_t size; };
extern const EmbeddedFile g_moduleSources[];
extern const char g_recompilerHash[];
extern const char g_recompilerHashLF[];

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
// The flags of the target come first, then the common flags. ComputeKey hashes them in this
// sequence, so the keys of the PC modules are the same as before the targets existed.
constexpr const char* kCommonFlags[] = {
    "-std=c++20", "-O2", "-DPPC_MODULE", "-ffreestanding", "-nostdinc", "-fno-exceptions", "-fno-rtti",
    "-fno-threadsafe-statics", "-fno-math-errno", "-fno-strict-aliasing", "-fno-stack-protector", "-funwind-tables",
    "-ffunction-sections", "-Wno-unused-label", "-Wno-unused-variable"
};
constexpr const char* kWindowsX64Flags[] = { "--target=x86_64-pc-windows-msvc" };
constexpr const char* kLinuxX64Flags[] = { "--target=x86_64-unknown-linux-gnu", "-fPIC", "-fvisibility=hidden" };
// x86-64 code has no fused multiply-add and char is signed there: keep both the same
constexpr const char* kLinuxArm64Flags[] = { "--target=aarch64-unknown-linux-gnu", "-fPIC", "-fvisibility=hidden",
                                             "-ffp-contract=off", "-fsigned-char" };
// Android reserves register x18, which the linux-gnu triple uses, so Android has its own triple.
// No outline atomics: they call a helper library that the module does not link.
constexpr const char* kAndroidArm64Flags[] = { "--target=aarch64-linux-android30", "-fPIC", "-fvisibility=hidden",
                                               "-ffp-contract=off", "-fsigned-char", "-mno-outline-atomics" };

constexpr const char* kMsvcLinkFlags[] = { "/dll", "/noentry", "/nodefaultlib", "/machine:x64", "/opt:ref", "/incremental:no" };
// -z defs: an unresolved symbol is a link error, not a failure when the game starts
constexpr const char* kGnuLinkFlags[] = { "-shared", "-nostdlib", "--gc-sections", "--eh-frame-hdr", "-z", "defs", "-z", "noexecstack" };
// Some Android devices use 16 KB memory pages: segments aligned to 16 KB load on all devices
constexpr const char* kAndroidLinkFlags[] = { "-shared", "-nostdlib", "--gc-sections", "--eh-frame-hdr", "-z", "defs",
                                              "-z", "noexecstack", "-z", "max-page-size=16384" };

// A system that a module is built for
struct Target
{
    const char* name;
    std::span<const char* const> flags;       // before kCommonFlags
    std::span<const char* const> linkFlags;
    bool msvcLinker;                          // lld-link syntax; otherwise GNU ld.lld syntax
    const char* ext;                          // of the module
    // The LLVM major version of a shared key, or 0. 0: only this system computes the key, and it
    // contains the size of the bundled clang. Otherwise two systems compute the key: the PC that
    // builds the module and the phone that imports it. The phone has no compiler, so the key
    // contains "llvm <major>", and Module_Build stops if the bundled clang has a different major
    // version. A shared key also hashes the text files with LF line ends (ComputeKey).
    int llvmMajor;
};
constexpr Target kWindowsX64 = { "windows-x64", kWindowsX64Flags, kMsvcLinkFlags, true, ".dll", 0 };
constexpr Target kLinuxX64 = { "linux-x64", kLinuxX64Flags, kGnuLinkFlags, false, ".so", 0 };
constexpr Target kLinuxArm64 = { "linux-arm64", kLinuxArm64Flags, kGnuLinkFlags, false, ".so", 0 };
// After an update of the bundled LLVM, change 23 to its major version: the key "llvm 23" stays
// valid only for code from clang 23.
constexpr Target kAndroidArm64 = { "android-arm64", kAndroidArm64Flags, kAndroidLinkFlags, false, ".so", 23 };

#if defined(_WIN32)
constexpr const Target& kHost = kWindowsX64;
#elif defined(__ANDROID__)
constexpr const Target& kHost = kAndroidArm64;
#elif defined(__aarch64__)
constexpr const Target& kHost = kLinuxArm64;
#else
constexpr const Target& kHost = kLinuxX64;
#endif
std::atomic<const Target*> s_buildTarget{ &kHost };   // Module_SetBuildTarget

// The bundled tools. On Windows, lld-link.exe is also the GNU linker: "-flavor gnu" as the first
// arguments selects it.
#ifdef _WIN32
constexpr const char* kClangName = "clang.exe";
constexpr const char* kLinkerName = "lld-link.exe";
#else
constexpr const char* kClangName = "clang";
constexpr const char* kLinkerName = "ld.lld";
#endif

bool IsHost(const Target& t) { return &t == &kHost; }
std::string GameId() { return Region_Current().gameId; }
// module/ for the host; module/<target>/ for a module that this program builds for a different system
fs::path ModuleDir(const fs::path& root, const Target& t = kHost) { return IsHost(t) ? root / "module" : root / "module" / t.name; }
fs::path DllPath(const fs::path& root, const Target& t = kHost) { return ModuleDir(root, t) / (GameId() + t.ext); }
fs::path KeyPath(const fs::path& root, const Target& t = kHost) { return ModuleDir(root, t) / (GameId() + ".key"); }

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

// A text file with LF line ends: each CR LF becomes LF
std::string LfText(const unsigned char* p, size_t n)
{
    std::string s;
    s.reserve(n);
    for (size_t i = 0; i < n; i++)
        if (p[i] != '\r' || i + 1 == n || p[i + 1] != '\n') s += (char)p[i];
    return s;
}

// Everything the module depends on: if any of it changes, the module is rebuilt. clang is not
// used for a target with a shared key.
// A shared key (Target::llvmMajor) hashes the support files and the recompiler with LF line ends.
// The PC and the phone can have different checkouts of the source: a Windows checkout
// (core.autocrlf=true) has CR LF, a Linux checkout has LF. The other keys hash the files as they
// are, so the PC modules that players have built stay valid. A shared key also needs the same
// game function overrides (PPC_OVERRIDE) on both systems: none of them can be for one system only.
std::string ComputeKey(const Target& t, const std::vector<uint8_t>& dol, const RecompInput& in, const fs::path& clang)
{
    Sha1 h;
    auto add = [&](const void* p, size_t n) { h.Update(p, n); h.Update("\0", 1); };
    auto adds = [&](const std::string& s) { add(s.data(), s.size()); };
    const bool shared = t.llvmMajor != 0;
    adds(std::format("abi {} api {}", kPPCModuleAbi, sizeof(PPCRuntimeApi)));
    adds(shared ? g_recompilerHashLF : g_recompilerHash);
    for (const EmbeddedFile* f = g_moduleSources; f->name; f++)
    {
        adds(f->name);
        if (shared) adds(LfText(f->data, f->size));
        else add(f->data, f->size);
    }
    for (const char* f : t.flags) adds(f);
    for (const char* f : kCommonFlags) adds(f);
    for (const char* f : t.linkFlags) adds(f);
    if (shared) adds(std::format("llvm {}", t.llvmMajor));
    else
    {
        std::error_code ec;
        adds(std::format("clang {}", fs::file_size(clang, ec)));
    }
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

// The major version of a clang, from its --version output, for example "clang version 23.1.7
// (https://github.com/llvm/llvm-project ...)" or "Ubuntu clang version 18.1.3". The output goes to
// the file log. 0 with error when the version is not known.
int ClangMajor(const fs::path& clang, const fs::path& log, ModuleProgress& progress, std::string& error)
{
    ToolRunner tools;   // stops clang if it still runs when this function returns
    std::string why;
    if (!tools.Start(clang, { "--version" }, log, "clang --version", why))
    {
        error = why;
        return 0;
    }
    ToolRunner::Result r;
    for (int waited = 0;; waited += 200)
    {
        const ToolRunner::Wait w = tools.WaitAny(200, r, why);
        if (w == ToolRunner::Wait::Finished) break;
        if (w == ToolRunner::Wait::Failed) { error = why; return 0; }
        if (progress.cancel) { error = "canceled"; return 0; }
        if (waited >= 30000) { error = "no answer after 30 s"; return 0; }
    }
    std::vector<uint8_t> b;
    ReadFile(log, b);
    const std::string out(b.begin(), b.end());
    const std::string first = out.substr(0, out.find_first_of("\r\n"));
    const size_t at = out.find("clang version ");
    const int major = at == std::string::npos ? 0 : atoi(out.c_str() + at + strlen("clang version "));
    if (r.exitCode != 0 || major <= 0)
    {
        error = std::format("exit code {}, output \"{}\"", r.exitCode, first);
        return 0;
    }
    return major;
}

// The key of a module for target t, from the installed main.dol
bool KeyFor(const Target& t, const fs::path& dataDir, std::string& key, std::string& error)
{
    std::vector<uint8_t> dol;
    RecompInput in;
    if (!MakeInput(dataDir, dol, in, error)) return false;
    key = ComputeKey(t, dol, in, t.llvmMajor ? fs::path() : FindTool(kClangName));
    return true;
}

bool ReadKeyFile(const fs::path& p, std::string& key)
{
    std::vector<uint8_t> b;
    if (!ReadFile(p, b)) return false;
    key.assign(b.begin(), b.end());
    return true;
}

// Writes the file's buffered data to the disk, so that a power loss after a rename cannot leave
// an empty or partial file under the new name
bool SyncFile(FILE* f)
{
    if (fflush(f) != 0) return false;
#ifdef _WIN32
    return _commit(_fileno(f)) == 0;
#else
    return fsync(fileno(f)) == 0;
#endif
}

// Writes a file in one step: a temporary file on the disk, then a rename over the old file. A
// failed write leaves no temporary file.
bool WriteFileAtomic(const fs::path& p, const std::string& head, const std::vector<uint8_t>& body)
{
    fs::path tmp = p;
    tmp += ".tmp";
    std::error_code ec;
    bool ok = false;
    if (FILE* f = Host_Open(tmp, "wb"))
    {
        ok = fwrite(head.data(), 1, head.size(), f) == head.size();
        ok = ok && (body.empty() || fwrite(body.data(), 1, body.size(), f) == body.size());
        ok = SyncFile(f) && ok;
        ok = fclose(f) == 0 && ok;
    }
    if (ok) fs::rename(tmp, p, ec);
    if (!ok || ec)
    {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::string HexDigest(Sha1& h)
{
    uint8_t d[20];
    h.Final(d);
    std::string s;
    for (uint8_t b : d) s += std::format("{:02x}", b);
    return s;
}

bool IsHex40(const std::string& s)
{
    return s.size() == 40 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// The header line of a .mrmodule file (module.h). Version 2 adds the SHA-1 of the .so: version 1
// had no check of the body.
struct MrHeader
{
    std::string gameId, target, key, sha1;
    uint64_t size = 0;
};
constexpr size_t kMaxHeader = 200;
constexpr const char* kMrVersion = "2";

enum class HeaderStatus
{
    Ok,
    NotModule,     // not a .mrmodule file, or a damaged header
    OldFormat,     // version 1, from a program before the SHA-1 check
    OtherFormat,   // a version that this program does not know
};

HeaderStatus ParseHeader(const std::string& line, MrHeader& h)
{
    std::istringstream s(line);
    std::string magic, version;
    if (!(s >> magic >> version) || magic != "MRMODULE") return HeaderStatus::NotModule;
    if (version == "1") return HeaderStatus::OldFormat;
    if (version != kMrVersion) return HeaderStatus::OtherFormat;
    if (!(s >> h.gameId >> h.target >> h.key >> h.size >> h.sha1)) return HeaderStatus::NotModule;
    return h.gameId.size() == 6 && h.key.size() == 40 && h.size > 0 && IsHex40(h.sha1) ? HeaderStatus::Ok : HeaderStatus::NotModule;
}

HeaderStatus ReadHeader(const fs::path& p, MrHeader& h)
{
    std::ifstream f(p, std::ios::binary);
    char line[kMaxHeader] = {};
    if (!f.getline(line, sizeof line)) return HeaderStatus::NotModule;   // also for a line that is too long
    return ParseHeader(line, h);
}

std::string MakeHeader(const std::string& gameId, const Target& t, const std::string& key, uint64_t size, const std::string& sha1)
{
    return std::format("MRMODULE {} {} {} {} {} {}\n", kMrVersion, gameId, t.name, key, size, sha1);
}

#ifdef __ANDROID__
// text with {0}, {1}, ... replaced by args; a placeholder without an argument stays
std::string Fill(const std::string& text, const std::vector<std::string>& args)
{
    std::string s;
    for (size_t i = 0; i < text.size(); i++)
    {
        const size_t close = text[i] == '{' ? text.find('}', i) : std::string::npos;
        if (close != std::string::npos && close > i + 1 && close - i <= 3 &&
            std::all_of(text.begin() + i + 1, text.begin() + close, [](char c) { return c >= '0' && c <= '9'; }))
        {
            const size_t n = (size_t)atoi(text.c_str() + i + 1);
            if (n < args.size())
            {
                s += args[n];
                i = close;
                continue;
            }
        }
        s += text[i];
    }
    return s;
}

// A message for the player: English for the log, the current language for the launcher
struct Msg
{
    const char* text = nullptr;   // English, with {0}, {1}, ... for args (a TR key)
    std::vector<std::string> args;
    std::string English() const { return Fill(text, args); }
    std::string Shown() const { return Fill(TR(text), args); }
};

Msg HeaderMessage(HeaderStatus s)
{
    switch (s)
    {
    case HeaderStatus::OldFormat:
        return { "This game code file comes from an older version of MyRecomp - Agents. Build it again with the PC program of "
                 "the same version as this app." };
    case HeaderStatus::OtherFormat:
        return { "This game code file comes from a different version of MyRecomp - Agents. Use the same version of the "
                 "program on the PC and on this device, and build the game code again." };
    default: return { "This file is not a game code file (.mrmodule)." };
    }
}

// Whether a .mrmodule file fits the installed game and this program; why says why not
bool HeaderFits(const MrHeader& h, const std::string& key, Msg& why)
{
    const std::string id = GameId();
    if (h.target != kAndroidArm64.name)
    {
        why = { "This game code file is for {0}, not for Android.", { h.target } };
        return false;
    }
    if (h.gameId != id)
    {
        why = { "This game code file is for the game {0}, but the installed game is {1}. Make the game code on the PC from the "
                "same disc.",
                { h.gameId, id } };
        return false;
    }
    if (h.key != key)
    {
        why = { "This game code file does not fit this version of MyRecomp - Agents or the installed game data. Use the same "
                "version of the program on the PC and on this device, and make the game code again." };
        return false;
    }
    return true;
}
#endif
}   // namespace

bool Module_SetBuildTarget(const char* name)
{
    const std::string n = name ? name : "";
    if (n.empty() || n == "host" || n == kHost.name) s_buildTarget = &kHost;
    else if (n == kAndroidArm64.name) s_buildTarget = &kAndroidArm64;
    else return false;
    LOG_INFO("module: build target {}", s_buildTarget.load()->name);
    return true;
}

fs::path Module_AndroidFilePath(const fs::path& root)
{
    return root / std::format("MyRecompAgents-{}-{}.mrmodule", GameId(), kAndroidArm64.name);
}

bool Module_UpToDate(const fs::path& root, const fs::path& dataDir, std::string& why)
{
    const Target& t = *s_buildTarget.load();
    std::error_code ec;
    if (!fs::exists(DllPath(root, t), ec)) { why = "not built yet"; return false; }
    std::string key, have, error;
    if (!KeyFor(t, dataDir, key, error)) { why = error; return false; }
    if (!ReadKeyFile(KeyPath(root, t), have)) { why = "no build record"; return false; }
    if (have != key)
    {
        why = "built by a different version of the game or from a different main.dol";
        return false;
    }
    // a module for a different system: the file for that system must be there too
    MrHeader h;
    if (!IsHost(t) && !(ReadHeader(Module_AndroidFilePath(root), h) == HeaderStatus::Ok && h.key == key))
    {
        why = "no " + Module_AndroidFilePath(root).filename().string();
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

namespace
{
// The file for the phone: the header line and the .so of target t (module.h)
bool WriteAndroidFile(const fs::path& root, const Target& t, const std::string& key, std::string& error)
{
    std::vector<uint8_t> so;
    const fs::path out = Module_AndroidFilePath(root);
    if (!ReadFile(DllPath(root, t), so) || so.empty())
    {
        error = "cannot read " + DllPath(root, t).string();
        return false;
    }
    Sha1 h;
    h.Update(so.data(), so.size());
    const std::string sha1 = HexDigest(h);
    if (!WriteFileAtomic(out, MakeHeader(GameId(), t, key, so.size(), sha1), so))
    {
        error = "Cannot write " + out.string() + ". Check that the drive has free space.";
        return false;
    }
    LOG_INFO("module: wrote {} ({} bytes of code, SHA-1 {})", out.string(), so.size(), sha1);
    return true;
}
}   // namespace

bool Module_Build(const fs::path& root, const fs::path& dataDir, ModuleProgress& progress, std::string& error)
{
#ifdef __ANDROID__
    (void)root, (void)dataDir, (void)progress;
    // the launcher's text (the same TR key)
    error = TR("This device cannot build the game code. The PC version of MyRecomp - Agents builds it from your disc data: "
               "in its launcher, open Android and choose Build game code for Android. Put the .mrmodule file on this "
               "device, for example in Download, then select it with the Import game code... button. Use the same version "
               "of the program on the PC and on this device.");
    return false;
#endif
    const Target& t = *s_buildTarget.load();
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
    // A shared key names the LLVM version instead of the compiler (Target::llvmMajor). Code from
    // a clang of a different version, for example after an LLVM update, would get the key of
    // code from the right version, and the phone would accept it: stop.
    if (t.llvmMajor)
    {
        std::error_code ec;
        const fs::path log = ModuleDir(root, t) / "clang-version.log";
        fs::create_directories(log.parent_path(), ec);
        std::string why;
        const int major = ClangMajor(clang, log, progress, why);
        fs::remove(log, ec);
        if (progress.cancel)
        {
            error = "canceled";
            return false;
        }
        if (major != t.llvmMajor)
        {
            LOG_ERROR("module: {} target needs clang {}; {} is {} (llvmMajor in runtime/module/module.cpp)", t.name, t.llvmMajor,
                      clang.string(), major ? std::format("clang {}", major) : why);
            error = major ? std::format("The game code for Android needs the compiler of LLVM {}, but {} is from LLVM {}. Use "
                                        "the llvm folder that comes with this version of MyRecomp - Agents.",
                                        t.llvmMajor, clang.string(), major)
                          : std::format("Cannot find out the version of the compiler {} ({}). The game code for Android needs "
                                        "the compiler of LLVM {}.",
                                        clang.string(), why, t.llvmMajor);
            return false;
        }
        LOG_INFO("module: {} is clang {}", clang.string(), major);
    }
    std::vector<uint8_t> dol;
    RecompInput in;
    if (!MakeInput(dataDir, dol, in, error)) return false;
    const std::string key = ComputeKey(t, dol, in, clang);
    // a module for a different system that is already built: only its file for that system is missing
    std::string have;
    std::error_code ec;
    if (!IsHost(t) && fs::exists(DllPath(root, t), ec) && ReadKeyFile(KeyPath(root, t), have) && have == key)
    {
        LOG_INFO("module: {} is up to date", DllPath(root, t).string());
        return WriteAndroidFile(root, t, key, error);
    }
    std::vector<RecompFile> files;
    if (!Recompile(in, files, error)) return false;
    LOG_INFO("module: recompiled main.dol into {} files in {:.1f} s", files.size(), secs());

    const fs::path dir = ModuleDir(root, t), work = dir / "build";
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
    progress.SetStage(IsHost(t) ? "Building the game for your PC..." : "Building the game code for Android...");
    LOG_INFO("module: compiling {} sources for {} with {} at a time ({})", sources.size(), t.name, jobs, clang.string());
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
            std::vector<std::string> args(t.flags.begin(), t.flags.end());
            args.insert(args.end(), std::begin(kCommonFlags), std::end(kCommonFlags));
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
    const fs::path tmp = dir / (GameId() + ".tmp" + t.ext);
    std::vector<std::string> args(t.linkFlags.begin(), t.linkFlags.end());
    if (t.msvcLinker)
    {
        args.push_back("/out:" + PathArg(tmp));
        args.push_back("/implib:" + PathArg(work / "module.lib"));
    }
    else
    {
        if (&t == &kAndroidArm64)
        {
            args.push_back("-soname");
            args.push_back(GameId() + ".so");
        }
        args.push_back("-o");
        args.push_back(PathArg(tmp));
    }
    for (auto& [name, size] : sources) args.push_back(PathArg(work / (name + ".obj")));
    // the object list as a response file: the command line would be too long
    const std::string rsp = ResponseFile(args);
    if (!WriteFile(work / "link.rsp", rsp.data(), rsp.size())) return fail("cannot write " + (work / "link.rsp").string());
    std::vector<std::string> linkArgs;
#ifdef _WIN32
    // lld-link.exe as the GNU linker: lld reads "-flavor" only as the first arguments of the command
    // line, not from a response file. The response file has Windows quoting (process_win32.cpp).
    if (!t.msvcLinker) linkArgs = { "-flavor", "gnu", "--rsp-quoting=windows" };
#endif
    linkArgs.push_back("@" + PathArg(work / "link.rsp"));
    if (!tools.Start(lld, linkArgs, work / "link.log", "link", why))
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
    const fs::path dll = DllPath(root, t), keyPath = KeyPath(root, t);
    for (int tries = 0;; tries++)
    {
        ec.clear();
        fs::remove(dll, ec);
        fs::rename(tmp, dll, ec);
        if (!ec || tries >= 60) break;
        if (tries == 0) LOG_WARN("module: {} is in use ({}); retrying", dll.string(), ec.message());
        Host_SleepMs(250);
    }
    if (ec)
    {
        error = "cannot replace " + dll.string() + " (" + ec.message() + "). Close other copies of the game and try again.";
        std::error_code ec2;
        fs::remove(tmp, ec2);
        if (!getenv("BKR_KEEP_MODULE_SOURCES")) fs::remove_all(work, ec2);   // no generated sources left behind
        return false;
    }
    if (!WriteFile(keyPath, key.data(), key.size()))
    {
        error = "cannot write " + keyPath.string();
        return false;
    }
    progress.done = progress.total.load();
    // the sources are the game's code in another form: they are not kept (BKR_KEEP_MODULE_SOURCES=1 keeps them)
    if (!getenv("BKR_KEEP_MODULE_SOURCES")) fs::remove_all(work, ec);
    if (!IsHost(t) && !WriteAndroidFile(root, t, key, error)) return false;
    LOG_INFO("module: built {} in {:.1f} s ({} compilers at once)", dll.string(), secs(), jobs);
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
#ifdef __ANDROID__
    // Android 14 asks for code that an app loads itself to be read-only (Module_Import sets this too)
    {
        std::error_code ec;
        fs::permissions(path, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace, ec);
        if (ec) LOG_WARN("module: cannot make {} read-only ({})", path.string(), ec.message());
    }
#endif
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

bool Module_Import(const fs::path& root, const fs::path& dataDir, const std::string& pathOrUri, std::string& error)
{
#ifdef __ANDROID__
    // the log gets the English text, the player the translation
    auto fail = [&](const Msg& m) {
        LOG_WARN("module: importing {} failed: {}", pathOrUri, m.English());
        error = m.Shown();
        return false;
    };
    std::string key, why;
    if (!KeyFor(kHost, dataDir, key, why)) return fail({ "Cannot read the installed game data ({0}).", { why } });
    // SDL opens content:// URIs from the file dialog through Java, and plain paths as files
    SDL_IOStream* io = SDL_IOFromFile(pathOrUri.c_str(), "rb");
    if (!io) return fail({ "Cannot open this file ({0}).", { SDL_GetError() } });
    struct Closer
    {
        SDL_IOStream* io;
        ~Closer() { SDL_CloseIO(io); }
    } closer{ io };
    std::string line;
    char c = 0;
    while (line.size() < kMaxHeader && SDL_ReadIO(io, &c, 1) == 1 && c != '\n') line += c;
    MrHeader h;
    const HeaderStatus status = c == '\n' ? ParseHeader(line, h) : HeaderStatus::NotModule;
    if (status != HeaderStatus::Ok) return fail(HeaderMessage(status));
    Msg misfit;
    if (!HeaderFits(h, key, misfit)) return fail(misfit);

    // A temporary file in module/. It replaces the old module only when it is complete, its SHA-1
    // is the one in the header, and it is on the disk.
    const fs::path dir = ModuleDir(root), dll = DllPath(root), tmp = dir / (GameId() + ".import.so");
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::remove(tmp, ec);
    FILE* out = Host_Open(tmp, "wb");
    if (!out) return fail({ "Cannot write {0}. Check that the device has free space.", { tmp.string() } });
    std::vector<uint8_t> buf(1 << 20);
    Sha1 sha;
    uint64_t left = h.size;
    bool readOk = true, writeOk = true, elf = false;
    while (left && readOk && writeOk)
    {
        const size_t got = SDL_ReadIO(io, buf.data(), (size_t)std::min<uint64_t>(left, buf.size()));
        if (got == 0)
        {
            readOk = false;
            break;
        }
        if (left == h.size) elf = got >= 4 && memcmp(buf.data(), "\x7f" "ELF", 4) == 0;
        sha.Update(buf.data(), got);
        writeOk = fwrite(buf.data(), 1, got, out) == got;
        left -= got;
    }
    writeOk = SyncFile(out) && writeOk;
    writeOk = fclose(out) == 0 && writeOk;
    const std::string digest = readOk ? HexDigest(sha) : std::string();
    if (!readOk || !writeOk || !elf || digest != h.sha1)
    {
        fs::remove(tmp, ec);
        if (!readOk)
            return fail({ "The game code file is incomplete. Download or copy it to this device again, then select it." });
        if (!writeOk) return fail({ "Cannot write {0}. Check that the device has free space.", { tmp.string() } });
        if (digest != h.sha1)
        {
            LOG_WARN("module: SHA-1 of the code is {}, the header says {}", digest, h.sha1);
            return fail({ "The game code file is damaged. Download or copy it to this device again, then select it." });
        }
        return fail(HeaderMessage(HeaderStatus::NotModule));
    }
    // Android 14 asks for code that an app loads itself to be read-only
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace, ec);
    fs::rename(tmp, dll, ec);
    if (ec)
    {
        const std::string reason = ec.message();
        fs::remove(tmp, ec);
        return fail({ "Cannot replace {0} ({1}).", { dll.string(), reason } });
    }
    if (!WriteFileAtomic(KeyPath(root), key, {})) return fail({ "Cannot write {0}. Check that the device has free space.", { KeyPath(root).string() } });
    LOG_INFO("module: imported {} ({} bytes, SHA-1 {}) from {}", dll.string(), h.size, digest, pathOrUri);
    return true;
#else
    (void)root, (void)dataDir, (void)pathOrUri;
    error = "Only the Android version imports game code files.";
    return false;
#endif
}

bool Module_ImportFromDropFolder(const fs::path& root, const fs::path& dataDir, std::string& message)
{
    message.clear();
#ifdef __ANDROID__
    const fs::path drop = Host_DropFolder();
    std::string key, have, error;
    if (drop.empty() || !KeyFor(kHost, dataDir, key, error)) return false;
    std::error_code ec;
    if (fs::exists(DllPath(root), ec) && ReadKeyFile(KeyPath(root), have) && have == key) return false;   // it fits already
    fs::path best;
    fs::file_time_type bestTime{};
    std::string misfit;   // why the last file that does not fit does not fit (for the player)
    for (fs::directory_iterator it(drop, ec), end; !ec && it != end; it.increment(ec))
    {
        std::string ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char ch) { return (char)tolower(ch); });
        std::error_code ec2;
        if (ext != ".mrmodule" || !it->is_regular_file(ec2)) continue;
        MrHeader h;
        Msg why;
        const HeaderStatus status = ReadHeader(it->path(), h);
        if (status != HeaderStatus::Ok) why = HeaderMessage(status);
        else HeaderFits(h, key, why);
        if (why.text)
        {
            LOG_INFO("module: {} does not fit: {}", it->path().string(), why.English());
            misfit = it->path().filename().string() + ": " + why.Shown();
            continue;
        }
        const fs::file_time_type time = it->last_write_time(ec2);
        if (best.empty() || time > bestTime) best = it->path(), bestTime = time;
    }
    if (best.empty())
    {
        message = misfit;
        return false;
    }
    if (!Module_Import(root, dataDir, best.string(), error))
    {
        message = best.filename().string() + ": " + error;
        return false;
    }
    LOG_INFO("module: installed the game code from {}", best.string());
    message = Msg{ "Installed the game code from {0}.", { best.filename().string() } }.Shown();
    return true;
#else
    (void)root, (void)dataDir;
    return false;
#endif
}
