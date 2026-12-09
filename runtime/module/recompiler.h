#pragma once
// The recompiler inside the exe: main.dol (from the player's disc) -> C++ sources of the
// game module (runtime/module/module_builder.cpp compiles them). A port of tools/recomp.py,
// whose output it reproduces (tools/check_recompiler.py compares the two).
#include <cstdint>
#include <string>
#include <vector>

struct RecompInput
{
    std::string gameId;       // R6QE69
    std::string regionName;   // USA
    std::string ns;           // r6qe69: C++ namespace of the generated code
    const uint8_t* dol = nullptr;
    size_t dolSize = 0;
    const uint32_t* funcs = nullptr;   // start, size pairs (runtime/module/functions_<id>.inc)
    size_t funcCount = 0;
    const uint32_t* jumpTables = nullptr;   // bcctr address, count, targets...; 0 ends
    struct Addr { std::string name; uint32_t addr; bool overridden; };
    std::vector<Addr> addrs;   // runtime/game_addrs.inc order
};

struct RecompFile
{
    std::string name;
    std::string text;
};

// Fills files with the generated sources: ppc_recomp.N.cpp, ppc_recomp_shared.h,
// ppc_func_mapping.cpp (as tools/recomp.py writes them, without names) and
// ppc_module_ovr.cpp (the module's override forwarders). False with error on bad input.
bool Recompile(const RecompInput& in, std::vector<RecompFile>& files, std::string& error);
