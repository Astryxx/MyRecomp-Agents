#pragma once
// Travel to the story's one-time places after the story (settings > Enhancements > Travel):
// a destination menu at the HQ Harrier, and the same places in F1. kernel/travel.cpp.
#include <string>

struct TravelPlace
{
    const char* refspec;   // the game's location ("0x461922C8" class + collection hash)
    const char* name;      // English, translated with TR() where shown
};
constexpr int kTravelPlaceCount = 4;
extern const TravelPlace kTravelPlaces[kTravelPlaceCount];   // the three story places, then HQ

struct TravelState
{
    bool reported = false;    // the game has answered since the setting was turned on
    bool storyDone = false;   // the story is finished (the Harrier offers Credits)
    bool canTravel = false;   // free play now: no cutscene, fade or menu holding the game
    std::string here;         // the player's current world (refspec), empty when unknown
};

// Game thread, once per frame between frames (kernel/debug_lua.cpp).
void Travel_GameTick();
// From the Lua error handler: true if the message was the travel chunk's report.
bool Travel_OnLuaMessage(const std::string& msg);
TravelState Travel_GetState();
// Any thread: travel to kTravelPlaces[place] at the next frame, if the game allows it then.
void Travel_Go(int place);
