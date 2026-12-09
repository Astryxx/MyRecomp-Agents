dbgjob = Classes.Job_PerFrameFunctionCallback:Spawn(function(job) job.callbackFunction = nil
UI:SpawnAndBlockRefSpec(DBG_SCRIPT, DBG_UI, DBG_DATA, DBG_ARG4, DBG_ARG5) end, "dbgminigame")
dbgjob:ExecuteAsIs()
