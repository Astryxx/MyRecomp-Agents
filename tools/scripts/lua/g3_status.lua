-- Story status for tools/g3_play.py. Raises an error so the result reaches the log as
-- "lua error: STATUS ..." (the game's print output is not logged).
--   cs/lock   cutscene queue length and lock count (Job_CutsceneController)
--   phase     PhaseManager.kActivePhase; level: the current level refspec
--   case, q   current case and active question
--   done      DBG_DONE, set by g3_skip.lua
--   ev        events that open a case (a table lead); "!" = already triggered
--   pev       paragraph events per level; "!" = already triggered
--   open      leads neither dormant (0) nor completed (4): name|state|command
local out = {}
for k, v in pairs(Classes.Lead.Leads) do
  if v.currentState ~= 0 and v.currentState ~= 4 then
    out[#out + 1] = Luattrib:GetCollectionName(k) .. "|" .. v.currentState .. "|" .. tostring(v.commandTbl["4454638C"])
  end
end
local ev = {}
for obj, topics in pairs(EventManager.Events) do
  for topic, ei in pairs(topics) do
    if type(ei.event.lead) == "table" then
      ev[#ev + 1] = "case:" .. tostring(obj) .. "/" .. tostring(topic) .. (ei.triggered and "!" or "")
    end
  end
end
local pev = {}
for lvl, list in pairs(EventManager.ParagraphEvents) do
  for p, ei in pairs(list) do pev[#pev + 1] = tostring(lvl) .. "/" .. tostring(p) .. (ei.triggered and "!" or "") end
end
local cq = Classes.Job_CutsceneController
local case = Classes.Case.currentCaseRefSpec
error(string.format("STATUS cs=%d lock=%d phase=%s level=%s case=%s q=%s done=%s ev=[%s] pev=[%s] open=[%s]",
  #cq.queue, cq.lockCount, tostring(PhaseManager.kActivePhase), tostring(Universe:GetCurrentLevelRefSpec()),
  tostring(case), tostring(Classes.Case.currentQuestion_iActive), tostring(DBG_DONE),
  table.concat(ev, ","), table.concat(pev, ","), table.concat(out, " ; ")))
