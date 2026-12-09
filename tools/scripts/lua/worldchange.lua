dbgjob = Classes.Job_PerFrameFunctionCallback:Spawn(function(job) job.callbackFunction = nil
Universe:RequestGameplayWorldChange(DBG_LOC)
dbgcond = ConditionCreate()
Universe:RequestTeleport(Universe:GetPlayerGameObject(), DBG_LOC, nil, dbgcond) end, "dbgworld")
dbgjob:ExecuteAsIs()
