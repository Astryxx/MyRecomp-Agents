dbgjob = Classes.Job_PerFrameFunctionCallback:Spawn(function(job) job.callbackFunction = nil
local p = Universe:GetPlayerGameObject()
local o = Universe:FindGameObject(DBG_PORTAL)
local t = Classes.Job_TeleportThroughPortal:Spawn(p, o)
t:ExecuteAsIs() end, "dbgportal")
dbgjob:ExecuteAsIs()
