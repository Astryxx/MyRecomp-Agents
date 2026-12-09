#include "releases.h"
#include "../kernel/host.h"

#include <cstdio>
#include <iterator>

namespace
{
constexpr KnownFile kFilesR6QE69[] = {
#include "files_r6qe69.inc"
};
constexpr KnownFile kFilesR5XP69[] = {
#include "files_r5xp69.inc"
};
constexpr KnownFile kFilesR5XJ13[] = {
#include "files_r5xj13.inc"
};

constexpr uint64_t TitleId(const char* id)
{
    return 0x00010000'00000000ull | ((uint64_t)(uint8_t)id[0] << 24) | ((uint64_t)(uint8_t)id[1] << 16) |
           ((uint64_t)(uint8_t)id[2] << 8) | (uint8_t)id[3];
}
}   // namespace

// Same order as the columns of game_addrs.inc (tools/regions.py). Console settings of each
// region as BlackKnightRecomp uses them (setting.txt AREA/MODEL/CODE/VIDEO/GAME, SYSCONF
// IPL.SADR country: 0x31 United States, 0x6E United Kingdom, 0x01 Japan).
// Note: the European and Japanese discs are R5X*, not R6Q*: their title IDs (save folders)
// are 00010000/52355850 and 00010000/5235584a.
const GameRelease kReleases[3] = {
    { "R6QE69", "USA", TitleId("R6QE"), "USA", "RVL-001(USA)", "LU", "NTSC", "US", 0x31,
      kFilesR6QE69, std::size(kFilesR6QE69) },
    { "R5XP69", "Europe", TitleId("R5XP"), "EUR", "RVL-001(EUR)", "LEH", "PAL", "EU", 0x6E,
      kFilesR5XP69, std::size(kFilesR5XP69) },
    { "R5XJ13", "Japan", TitleId("R5XJ"), "JPN", "RVL-001(JPN)", "LJ", "NTSC", "JP", 0x01,
      kFilesR5XJ13, std::size(kFilesR5XJ13) },
};

const char* const kReleaseNames = "USA, Europe or Japan";

const GameRelease* Release_Find(const std::string& gameId)
{
    for (auto& r : kReleases)
        if (gameId == r.gameId) return &r;
    return nullptr;
}

std::string Release_InstalledId(const std::filesystem::path& data)
{
    char id[6] = {};
    FILE* f = Host_Open((data / "sys" / "boot.bin").c_str(), "rb");
    if (!f) return {};
    size_t n = fread(id, 1, 6, f);
    fclose(f);
    return n == 6 ? std::string(id, 6) : std::string();
}
