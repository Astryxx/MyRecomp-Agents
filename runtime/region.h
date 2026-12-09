#pragma once
// The release being played (USA R6QE69, Europe R5XP69 or Japan R5XJ13), picked from the installed disc's game
// ID before the game starts: its recompiled code (built on the player's PC), its game addresses (game_addrs.h) and
// what the system HLE reports (title ID, save folder, console region).
#include "cpu/ppc_context.h"
#include "install/releases.h"

#include <string>

// Selects the release (its game addresses); false with a message if the ID is not a
// supported release.
bool Region_Select(const std::string& gameId, std::string& error);
// Then its recompiled code: the game module (module/module.h) or, in builds that link the
// generated code (BKR_STATIC_GAME), Region_StaticCode().
bool Region_UseCode(const PPCRegionCode* code, std::string& error);
#ifdef BKR_STATIC_GAME
const PPCRegionCode* Region_StaticCode(std::string& error);
#endif
const GameRelease& Region_Current();
// A release has been selected (false in the launcher before the game is installed)
bool Region_Selected();
const PPCRegionCode& Region_Code();
// "/title/00010000/52343245/data"
std::string Region_TitleDataDir();
// The release's TV format is PAL (else NTSC)
inline bool IsPal() { return std::string(Region_Current().video) == "PAL"; }
// The Japanese release (R5XJ13)
inline bool IsJapan() { return std::string(Region_Current().area) == "JPN"; }
// The Wii system language the game sees (IPL.LNG): the setting, except that the Japanese
// release is always in Japanese, as on a Japanese Wii (your answer, open question Q16).
int Region_SystemLanguage();
// The European release at 50 Hz: "PAL mode" (config [Video] pal_50hz; Dolphin's PAL60 off).
bool Region_Pal50();
