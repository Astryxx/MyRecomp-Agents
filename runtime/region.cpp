#include "region.h"
#include "game_addrs.h"
#include "log.h"
#include "config.h"

#include <format>

#ifdef BKR_STATIC_GAME
extern const PPCRegionCode* const g_ppcRegionCode[];   // generated/ppc_regions.cpp
#endif

namespace
{
// one table per release, columns of game_addrs.inc in kReleases order (tools/regions.py order)
#define GAME_ADDR(name, kind, usa, eur, jpn) usa,
constexpr uint32_t kAddrsR6QE69[] = {
#include "game_addrs.inc"
};
#undef GAME_ADDR
#define GAME_ADDR(name, kind, usa, eur, jpn) eur,
constexpr uint32_t kAddrsR5XP69[] = {
#include "game_addrs.inc"
};
#undef GAME_ADDR
#define GAME_ADDR(name, kind, usa, eur, jpn) jpn,
constexpr uint32_t kAddrsR5XJ13[] = {
#include "game_addrs.inc"
};
#undef GAME_ADDR
const uint32_t* const kAddrs[] = { kAddrsR6QE69, kAddrsR5XP69, kAddrsR5XJ13 };
static_assert(std::size(kAddrs) == std::size(kReleases));

const GameRelease* s_release = nullptr;
const PPCRegionCode* s_code = nullptr;
}   // namespace

const uint32_t* g_gameAddrs = nullptr;
const PPCFunc* g_ppcOriginals = nullptr;
PPCFunc g_ppcOverrides[(uint32_t)GA::Count] = {};

bool Region_Select(const std::string& gameId, std::string& error)
{
    const GameRelease* rel = Release_Find(gameId);
    if (!rel)
    {
        error = std::format("the installed game ({}) is not MySims Agents ({})", gameId, kReleaseNames);
        return false;
    }
    s_release = rel;
    g_gameAddrs = kAddrs[rel - kReleases];
    LOG_INFO("game release: {} ({})", rel->name, rel->gameId);
    return true;
}

bool Region_UseCode(const PPCRegionCode* code, std::string& error)
{
    if (!code || std::string(code->gameId) != s_release->gameId)
    {
        error = std::format("the game code is not for the {} release ({})", s_release->name, s_release->gameId);
        return false;
    }
    if (code->addrCount != (uint32_t)GA::Count)
    {
        error = "the recompiled code is out of date (runtime/game_addrs.inc changed)";
        return false;
    }
    s_code = code;
    g_ppcOriginals = code->originals;
    return true;
}

#ifdef BKR_STATIC_GAME
const PPCRegionCode* Region_StaticCode(std::string& error)
{
    std::string built;
    for (const PPCRegionCode* const* c = g_ppcRegionCode; *c; c++)
    {
        if (std::string(s_release->gameId) == (*c)->gameId) return *c;
        built += std::string(built.empty() ? "" : ", ") + (*c)->gameId;
    }
    error = std::format("this build does not contain the code of the {} release ({}); it was built for {}",
                        s_release->name, s_release->gameId, built);
    return nullptr;
}
#endif

const GameRelease& Region_Current() { return *s_release; }
bool Region_Selected() { return s_release != nullptr; }
const PPCRegionCode& Region_Code() { return *s_code; }

int Region_SystemLanguage() { return IsJapan() ? 0 : g_config.language; }
bool Region_Pal50() { return IsPal() && g_config.pal50; }

std::string Region_TitleDataDir()
{
    return std::format("/title/{:08x}/{:08x}/data", (uint32_t)(s_release->titleId >> 32), (uint32_t)s_release->titleId);
}
