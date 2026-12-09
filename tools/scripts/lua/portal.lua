local p = Universe:GetPlayerGameObject()
local o = Universe:FindGameObject(DBG_PORTAL)
dbgtp = Classes.Job_TeleportThroughPortal:Spawn(p, o)
dbgtp:ExecuteAsIs()
