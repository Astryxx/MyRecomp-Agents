-- Travel to the story places after the story (settings > Enhancements > Travel).
-- tools/gen_lua_chunks.py compiles this file into runtime/lua/chunks.inc. kernel/travel.cpp runs
-- the chunk when the setting is turned on, and when travel_poll.lua reports that the game loaded
-- its scripts without it. The chunk can run more than one time.
--
-- After the story, the game replaces the take-off of the Harrier at HQ with the credits (the
-- "credits location" unlock). This chunk adds the take-off again. It shows the destination menu of
-- the game (UISocialize, as the EnableAllPortals list in Harrier.lua) with the story places. The
-- trip uses the world change of the game. It does not use the flight cutscenes, because after the
-- story they end with a black screen. The credits stay available.
--
-- The buttons in F1 > Enhancements > Travel use BkrTravelGo (travel_go.lua). They include the way
-- back to HQ.

BKR_TRAVEL_ON = true
BKR_TRAVEL_PLACES = {
  "0x461922C80x89CE2B6E", -- zoe_exterior
  "0x461922C80xD3C4F8AF", -- temple_exterior
  "0x461922C80x98411E8D"  -- ski_lodge_exterior
}

-- the story is finished: the condition the Harrier's Credits option uses
function BkrStoryDone()
  return Unlocks ~= nil and Unlocks:IsUnlocked("0xA5DCD4850xF2B8FA6A") == true
end

-- free play: no cutscene queued or holding the game, no fade running, saving allowed
function BkrCanTravel()
  if not BkrStoryDone() then return false end
  local p = Universe:GetPlayerGameObject()
  if p == nil or p.containingWorld == nil then return false end
  local cq = Classes.Job_CutsceneController
  if cq == nil or #cq.queue > 0 or cq.lockCount > 0 then return false end
  if GameManager:IsFadeCompleted() ~= true then return false end
  return GameManager:IsSaveEnabled() == true
end

-- the world change of the game's own Job_EnterEBR, inside a job (it blocks): if the teleport
-- fails, back to where the player was
function BkrWorldChange(loc)
  local p = Universe:GetPlayerGameObject()
  local from = p.containingWorld.refSpec
  Universe:RequestGameplayWorldChange(loc)
  local cond = ConditionCreate()
  Universe:RequestTeleport(p, loc, nil, cond)
  if cond:BlockOn() ~= BlockingResult.Succeeded then
    Universe:RequestGameplayWorldChange(from)
    cond = ConditionCreate()
    Universe:RequestTeleport(p, from, nil, cond)
    cond:BlockOn()
  end
end

function BkrTravelGo(loc)
  if not BkrCanTravel() then return end
  if Universe:GetPlayerGameObject().containingWorld.refSpec == loc then return end
  local job = Classes.Job_PerFrameFunctionCallback:Spawn(function(j)
    j.callbackFunction = nil
    BkrWorldChange(loc)
  end, "bkrtravel")
  job:ExecuteAsIs()
end

-- Shows the destination menu on an interaction that has the SocialUICallback of the Harrier. The
-- callback stores the selection and signals inputCondition. This function waits and returns the
-- selected place or nil. The labels come from travel_names.lua, because the game cannot read the
-- names of the places from HQ.
function BkrHarrierMenu(self)
  self.entryList = {}
  self.chosenRefSpec = nil
  self.inputCondition = ConditionCreate()
  local buttons = {}
  for i, loc in ipairs(BKR_TRAVEL_PLACES) do
    self.entryList[i] = loc
    -- shown as written (only a "0x..." string key would be looked up)
    buttons[i] = {nil, nil, BKR_TRAVEL_NAMES and BKR_TRAVEL_NAMES[i] or "?"}
  end
  self.uiSocialize = UI:Spawn("UISocialize", self, buttons, "", nil, "", nil)
  self.inputCondition:BlockOn()
  -- Exit (B): the game's callback leaves the menu up
  if self.uiSocialize ~= nil then
    self.uiSocialize:ForceExit()
    self.uiSocialize = nil
  end
  return self.chosenRefSpec
end

local T = Classes and Classes.Harrier_Interaction_TakeOff
if T ~= nil and T.bkrTest == nil then
  T.bkrTest = T.Test
  T.bkrAction = T.Action
  function T:Test(sim, obj, autonomous)
    if BKR_TRAVEL_ON and sim == Universe:GetPlayerGameObject() and BkrStoryDone() then
      return true
    end
    return T.bkrTest(self, sim, obj, autonomous)
  end
  function T:Action(sim, obj)
    if not (BKR_TRAVEL_ON and BkrStoryDone()) then
      return T.bkrAction(self, sim, obj)
    end
    local result, reason = self:RouteToSlotBlocking(sim, obj, 0)
    if result ~= BlockingResult.Succeeded then
      return result, reason
    end
    local loc = BkrHarrierMenu(self)
    if loc ~= nil then
      BkrWorldChange(loc)
    end
  end
  -- B cancels the interaction while the menu waits: close the menu then, as the game's own
  -- social menu does (Social_TalkPlusPlusPlus:Destructor). Destructors run derived to root from
  -- a list the class system builds once, so it is cleared to be built again with this one.
  function T:Destructor()
    if self.uiSocialize ~= nil and self.uiSocialize.isValid then
      self.uiSocialize:ForceExit()
    end
    self.uiSocialize = nil
  end
  rawset(rawget(T, "_dtrFuncLists"), "Destructor", nil)
  rawset(rawget(T, "_rtdFuncLists"), "Destructor", nil)
end
