-- One story step for tools/g3_play.py, run as a per-frame job (as the casebook's LeadSkipMode
-- does): complete the most advanced open lead (Shown > Precompleted > Enabled) and clean up its
-- events; with no open lead, trigger one untriggered case-opening event. Errors inside a job
-- are not reported, so the outcome goes to the DBG_DONE global (read by g3_status.lua).
DBG_DONE = nil
dbgjob = Classes.Job_PerFrameFunctionCallback:Spawn(function(job)
  job.callbackFunction = nil
  local pick, best = nil, 0
  local pref = {[2] = 3, [3] = 2, [1] = 1}
  for k, v in pairs(Classes.Lead.Leads) do
    local p = pref[v.currentState]
    if p ~= nil and p > best then pick, best = k, p end
  end
  if pick ~= nil then
    DBG_DONE = "running " .. tostring(pick)
    Classes.Lead.Leads[pick]:Complete(true)
    EventManager:CleanUpLead(pick)
    DBG_DONE = "skipped " .. tostring(pick)
    return
  end
  for obj, topics in pairs(EventManager.Events) do
    for topic, ei in pairs(topics) do
      if type(ei.event.lead) == "table" and not ei.triggered then
        ei.triggered = true
        DBG_DONE = "opened case via " .. tostring(obj) .. "/" .. tostring(topic)
        return
      end
    end
  end
  DBG_DONE = "none"
end, "dbgskip")
dbgjob:ExecuteAsIs()
