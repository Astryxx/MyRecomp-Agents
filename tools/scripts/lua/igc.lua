dbgjob = Classes.Job_PerFrameFunctionCallback:Spawn(function(job) job.callbackFunction = nil
dbgigc = Classes.Job_CutsceneController:ExecuteCutscene(DBG_IGC) end, "dbgigc")
dbgjob:ExecuteAsIs()
