-- Settings > Enhancements > Travel: the game's state, every few seconds while the setting is on
-- (kernel/travel.cpp). Reported through the chunk's error message, which the runtime takes:
-- "BKR_TRAVEL <loaded> <installed> <story done> <can travel> <names> <language> <world>"
local T = Classes and Classes.Harrier_Interaction_TakeOff
local done = Unlocks ~= nil and Unlocks:IsUnlocked("0xA5DCD4850xF2B8FA6A") == true
local can = BkrCanTravel ~= nil and BkrCanTravel()
local here = ""
local p = Universe and Universe:GetPlayerGameObject()
if p ~= nil and p.containingWorld ~= nil then here = tostring(p.containingWorld.refSpec) end
local lang = UIEngineUtils and UIEngineUtils:GetLanguageEnum() or -1
local function b(v) return v and "1" or "0" end
error("BKR_TRAVEL " .. b(T ~= nil) .. " " .. b(T ~= nil and T.bkrTest ~= nil and BkrTravelGo ~= nil) .. " " ..
  b(done) .. " " .. b(can) .. " " .. b(BKR_TRAVEL_NAMES ~= nil) .. " " .. tostring(lang) .. " " .. here)
