#pragma once
// Automatic resolution (g_config.autoResolution): lowers the internal resolution while the
// graphics card can't keep up and raises it again when it can (see auto_res.cpp). Render
// thread, except AutoRes_LoweredFrom.

// The scale to render at: `wanted` (the setting, or the window's with Auto), or lower.
int AutoRes_Scale(int wanted);
// Once per presented frame: the time since the previous one, how long Present() blocked
// and the scale the player asked for.
void AutoRes_Frame(double intervalMs, double presentBlockMs, int wanted);
// The GPU time of a frame, when its timer query comes back.
void AutoRes_GpuTime(double ms);
// While lowered: the scale the player asked for (for the settings), else 0.
int AutoRes_LoweredFrom();
// The scale in use now. Any thread.
int AutoRes_CurrentScale();
