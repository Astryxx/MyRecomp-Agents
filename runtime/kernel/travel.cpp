// Travel to the story places after the story (settings > Enhancements > Travel). Lua chunks do the
// work (runtime/lua/travel*.lua). tools/gen_lua_chunks.py compiles them into
// runtime/lua/chunks.inc, and the queue in kernel/debug_lua.cpp runs them between frames on the
// game thread:
// - travel.lua adds a destination menu to the Harrier at HQ and defines the trip. The runtime
//   sends it when the setting is turned on, and again after the game loads its scripts into a
//   new Lua state.
// - travel_poll.lua reports the state of the game at intervals of 2 seconds.
// - travel_names.lua supplies the names of the places in the language of the game. The runtime
//   reads them from the text files, because the game loads the text of a place only while the
//   player is there.
// - travel_go.lua starts one trip from the F1 menu.
// - travel_off.lua restores the Harrier of the game.
#include "travel.h"
#include "../config.h"
#include "../log.h"
#include "../ios/disc.h"
#include "../lua/chunks.inc"

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>

void DebugLua_QueueQuiet(const std::string& code);   // kernel/debug_lua.cpp

namespace
{
constexpr auto kPollEvery = std::chrono::seconds(2);

// game thread only
bool s_wasOn = false;
std::chrono::steady_clock::time_point s_nextPoll{};
int s_namesFailedLang = -2;   // a language with no names in the text files (English is sent; not read again)
bool s_namesQueued = false;   // the names chunk is queued and has not been reported yet

// read by the settings panel (window thread)
std::atomic<bool> s_reported{ false }, s_storyDone{ false }, s_canTravel{ false };
std::mutex s_hereMutex;
std::string s_here;

std::string Chunk(const unsigned char* data, size_t size) { return std::string((const char*)data, size); }

// A Lua 5.1 string constant as the Wii's dump stores it: a 4-byte big-endian length that counts
// the NUL, the text, the NUL.
std::string LuaConst(const std::string& s)
{
    uint32_t n = (uint32_t)s.size() + 1;
    std::string out{ (char)(n >> 24), (char)(n >> 16), (char)(n >> 8), (char)n };
    out += s;
    out += '\0';
    return out;
}

// Replaces one string constant of a compiled chunk. A dump holds no offsets, so the constant may
// change length.
bool ReplaceConst(std::string& chunk, const std::string& from, const std::string& to)
{
    std::string f = LuaConst(from);
    size_t at = chunk.find(f);
    if (at == std::string::npos) return false;
    chunk.replace(at, f.size(), LuaConst(to));
    return true;
}

// the game's language (UIEngineUtils:GetLanguageEnum, Constants.SupportedLanguages) to the suffix
// of its text files
const char* LanguageSuffix(int lang)
{
    switch (lang)
    {
    case 0: return "jpn_jp";
    case 1: return "eng_us";
    case 2: return "ger_de";
    case 3: return "fre_fr";
    case 4: return "spa_es";
    case 5: return "ita_it";
    case 6: return "dut_nl";
    case 10: return "dan_dk";
    case 11: return "nor_no";
    case 14: return "por_pt";
    case 15: return "swe_se";
    default: return nullptr;
    }
}

uint32_t BE32(const std::string& d, size_t at)
{
    auto b = [&](size_t i) { return (uint32_t)(uint8_t)d[at + i]; };
    return b(0) << 24 | b(1) << 16 | b(2) << 8 | b(3);
}

// One string from a text file ("STGS", version, count, 0, count x {hash, offset}, the strings).
bool StringFromTable(const std::string& d, uint32_t key, std::string& out)
{
    if (d.size() < 16 || d.compare(0, 4, "STGS") != 0) return false;
    uint32_t count = BE32(d, 8);
    size_t base = 16 + (size_t)count * 8;
    if (base > d.size()) return false;
    for (uint32_t i = 0; i < count; i++)
    {
        if (BE32(d, 16 + (size_t)i * 8) != key) continue;
        size_t at = base + BE32(d, 20 + (size_t)i * 8);
        if (at >= d.size()) return false;
        size_t end = d.find('\0', at);
        if (end == std::string::npos) return false;
        out = d.substr(at, end - at);
        return true;
    }
    return false;
}

// The Harrier's three places: their LocationName string and the text file of their level (the
// full table "<language>.str" has them too).
struct PlaceText
{
    uint32_t key;
    const char* level;
};
constexpr PlaceText kPlaceText[3] = {
    { 0xD2EFDCA8, "zoe" },
    { 0x26571329, "temple" },
    { 0xC7630853, "ski" },
};

bool PlaceName(const char* suffix, const PlaceText& p, std::string& out)
{
    for (std::string file : { std::string("Text/") + p.level + "_" + suffix + ".str", std::string("Text/") + suffix + ".str" })
    {
        std::string d;
        if (Disc_ReadFileByPath(file, d) && StringFromTable(d, p.key, out) && !out.empty() && out.size() < 64) return true;
    }
    return false;
}

void SendNames(int lang)
{
    const char* suffix = LanguageSuffix(lang);
    std::string name[3];
    bool ok = suffix != nullptr && lang != s_namesFailedLang;
    for (int i = 0; ok && i < 3; i++) ok = PlaceName(suffix, kPlaceText[i], name[i]);
    if (!ok)
    {
        // English, as in F1
        if (lang != s_namesFailedLang)
            LOG_WARN("travel: no place names for game language {}; the Harrier menu shows them in English", lang);
        s_namesFailedLang = lang;
        for (int i = 0; i < 3; i++) name[i] = kTravelPlaces[i].name;
    }
    std::string code = Chunk(kLuaTravelNames, sizeof(kLuaTravelNames));
    for (int i = 0; i < 3; i++)
        if (!ReplaceConst(code, "BKR_TRAVEL_NAME_" + std::to_string(i + 1), name[i]))
        {
            LOG_ERROR("travel: the names chunk has no place for name {}", i + 1);
            return;
        }
    if (ok) LOG_INFO("travel: Harrier menu names {}, {}, {} ({})", name[0], name[1], name[2], suffix);
    DebugLua_QueueQuiet(code);
    s_namesQueued = true;
}
}

const TravelPlace kTravelPlaces[kTravelPlaceCount] = {
    { "0x461922C80x89CE2B6E", "Zoe's mansion" },   // zoe_exterior
    { "0x461922C80xD3C4F8AF", "The temple" },      // temple_exterior
    { "0x461922C80x98411E8D", "The ski lodge" },   // ski_lodge_exterior
    { "0x461922C80xD04B87FD", "Back to HQ" },      // hq_exterior, by the train station
};

void Travel_GameTick()
{
    if (!g_config.travelStoryPlaces)
    {
        if (s_wasOn)
        {
            DebugLua_QueueQuiet(Chunk(kLuaTravelOff, sizeof(kLuaTravelOff)));
            LOG_INFO("travel: off");
        }
        s_wasOn = false;
        s_reported = false;
        return;
    }
    auto now = std::chrono::steady_clock::now();
    if (!s_wasOn)
    {
        LOG_INFO("travel: on");
        s_wasOn = true;
        DebugLua_QueueQuiet(Chunk(kLuaTravel, sizeof(kLuaTravel)));
    }
    else if (now < s_nextPoll)
        return;
    s_nextPoll = now + kPollEvery;
    DebugLua_QueueQuiet(Chunk(kLuaTravelPoll, sizeof(kLuaTravelPoll)));
}

// game thread, from the Lua error handler while the poll chunk runs
bool Travel_OnLuaMessage(const std::string& msg)
{
    size_t at = msg.find("BKR_TRAVEL ");
    if (at == std::string::npos) return false;
    std::istringstream in(msg.substr(at + 11));
    int loaded = 0, installed = 0, done = 0, can = 0, names = 0, lang = -1;
    std::string here;
    if (!(in >> loaded >> installed >> done >> can >> names >> lang)) return true;
    in >> here;
    if (!g_config.travelStoryPlaces) return true;
    if ((done != 0) != s_storyDone || !s_reported)
        LOG_INFO("travel: story {}", done ? "finished" : "not finished");
    if (names) s_namesQueued = false;
    if (loaded && !installed)
    {
        // the game loaded its scripts anew
        DebugLua_QueueQuiet(Chunk(kLuaTravel, sizeof(kLuaTravel)));
        s_nextPoll = std::chrono::steady_clock::now();
        s_namesQueued = false;
    }
    else if (installed && !names && lang >= 0 && !s_namesQueued)
        SendNames(lang);
    s_storyDone = done != 0;
    s_canTravel = can != 0;
    s_reported = true;
    std::lock_guard lk(s_hereMutex);
    s_here = here;
    return true;
}

TravelState Travel_GetState()
{
    TravelState s;
    s.reported = s_reported && g_config.travelStoryPlaces;
    s.storyDone = s_storyDone;
    s.canTravel = s_canTravel;
    std::lock_guard lk(s_hereMutex);
    s.here = s_here;
    return s;
}

void Travel_Go(int place)
{
    if (place < 0 || place >= kTravelPlaceCount || !g_config.travelStoryPlaces) return;
    std::string code = Chunk(kLuaTravelGo, sizeof(kLuaTravelGo));
    const char* ref = kTravelPlaces[place].refspec;
    if (!ReplaceConst(code, "0x461922C80x00000000", ref))
    {
        LOG_ERROR("travel: the go chunk has no place to write {}", ref);
        return;
    }
    LOG_INFO("travel: to {} ({})", kTravelPlaces[place].name, ref);
    DebugLua_QueueQuiet(code);
    s_canTravel = false;   // until the next report
}
