-- Field of view (kernel/fov.cpp): cutscenes keep the game's framing. Every cutscene, the flights
-- between islands included, runs through the cutscene director, so its start and end are told to
-- the runtime: CameraController:SetFixedCamera with a marker string, which the runtime takes and
-- the game never sees. Installed once per Lua state; reports with error(), as the travel chunks do.
local C = Classes and Classes.Job_CutsceneController
if C == nil then
  error("BKR_FOV wait")
end
if C.bkrStartup == nil then
  C.bkrStartup = C.CutsceneStartup
  C.bkrShutdown = C.CutsceneShutdown
  function C:CutsceneStartup()
    CameraController:SetFixedCamera("BKR_FOV_CUTSCENE_ON")
    return C.bkrStartup(self)
  end
  function C:CutsceneShutdown(bCanBlock)
    -- the game's shutdown runs once (bDoShutdown), whether the cutscene ends or is destroyed
    local running = self.bDoShutdown
    C.bkrShutdown(self, bCanBlock)
    if running then
      CameraController:SetFixedCamera("BKR_FOV_CUTSCENE_OFF")
    end
  end
end
error("BKR_FOV ok")
