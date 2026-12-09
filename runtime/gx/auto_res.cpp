// Automatic resolution (F1 > Video, "Lower the resolution when the graphics card falls behind").
//
// The graphics card is behind when the game misses its frame rate, Present() blocks and the
// GPU's own time per frame (timer queries from after one Present to before the next) is near
// the frame's length. Without VSync, Present waits only when the driver's queue of finished
// frames is full, that is when the GPU takes longer per frame than the game. A slow CPU (or a
// shader compile hitch) misses frames without that, and a lower resolution would not help
// it, so it is left alone.
//
// Lowering: one step after two such seconds in a row. Raising: one step after a run of good
// seconds, and only when the GPU time measured now, scaled by the pixel count of the next
// step, still fits in 75% of the frame (the GPU time is an upper bound, so this errs on the
// side of staying). A raise that has to be taken back within 15 s doubles the next wait, so the
// resolution doesn't see-saw.
#include "auto_res.h"
#include "../config.h"
#include "../log.h"
#include "../region.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

extern "C" uint32_t g_cfgFrameRate;   // 30 or 60 (cpu/cpu.cpp)

namespace
{
constexpr int kMaxScale = 8;
std::atomic<int> s_cap{ kMaxScale };   // highest scale allowed now (kMaxScale: no limit)
std::atomic<int> s_lowered{ 0 };       // the scale the player asked for, while lowered (else 0)
std::atomic<int> s_current{ 1 };       // the scale in use (renderer)

// one-second window
double s_winMs = 0, s_blockMs = 0, s_gpuMs = 0;
int s_frames = 0, s_gpuFrames = 0;
int s_badSeconds = 0, s_goodSeconds = 0;
int s_raiseWait = 10;          // good seconds needed before a raise
int s_sinceRaise = 1 << 20;    // seconds since the last raise

double TargetMs()
{
    double fps = g_cfgFrameRate >= 60 ? 60.0 : 30.0;
    if (Region_Selected() && Region_Pal50()) fps *= 50.0 / 60.0;
    return 1000.0 / fps;
}

void Window(int wanted)
{
    const double target = TargetMs();
    const double fpsRatio = s_frames * target / s_winMs;
    const double block = s_blockMs / s_frames;
    const double gpu = s_gpuFrames ? s_gpuMs / s_gpuFrames : 0.0;
    s_sinceRaise++;
    // the GPU's own time must be near the frame too: with VSync on, Present also waits for the
    // screen, so a slow CPU would otherwise look like a slow graphics card
    const bool behind = fpsRatio < 0.95 && block > 2.0 && gpu > target * 0.85;
    if (behind && s_current > 1)
    {
        s_goodSeconds = 0;
        if (++s_badSeconds >= 2)
        {
            const int to = s_current - 1;
            if (s_sinceRaise <= 15) s_raiseWait = std::min(s_raiseWait * 2, 160);
            s_cap = to;
            s_lowered = wanted;
            s_badSeconds = 0;
            LOG_INFO("auto resolution: lowered to {}x ({:.0f}% of the frame rate, Present waited {:.1f} ms a frame, GPU {:.1f} ms)", to,
                     fpsRatio * 100, block, gpu);
        }
        return;
    }
    s_badSeconds = 0;
    if (s_cap >= wanted)
    {
        s_goodSeconds = 0;
        return;
    }
    const int cur = s_current;
    const double next = cur + 1.0;
    // the frame the game actually paces to (its menus can run at 60 with the 30 fps setting)
    const double pace = std::min(target, s_winMs / s_frames);
    const bool roomy = gpu > 0 && gpu * (next * next) / (cur * cur) < pace * 0.75;
    if (fpsRatio >= 0.98 && block < 0.5 && roomy)
    {
        if (++s_goodSeconds >= s_raiseWait)
        {
            const int to = s_current + 1;
            s_cap = to >= wanted ? kMaxScale : to;
            if (to >= wanted) s_lowered = 0;
            s_goodSeconds = 0;
            s_sinceRaise = 0;
            LOG_INFO("auto resolution: raised to {}x (GPU {:.1f} ms a frame)", to, gpu);
        }
    }
    else
        s_goodSeconds = 0;
}
}   // namespace

int AutoRes_Scale(int wanted)
{
    if (!g_config.autoResolution)
    {
        s_cap = kMaxScale;
        s_lowered = 0;
        s_current = wanted;
        return wanted;
    }
    // a new setting (or window size) above the old one starts from the top again
    if (s_lowered && wanted != s_lowered.load()) s_cap = kMaxScale, s_lowered = 0;
    s_current = std::min(wanted, s_cap.load());
    return s_current.load();
}

void AutoRes_Frame(double intervalMs, double presentBlockMs, int wanted)
{
    if (!g_config.autoResolution || intervalMs <= 0 || intervalMs > 1000) return;   // paused, loading
    s_winMs += intervalMs;
    s_blockMs += presentBlockMs;
    s_frames++;
    if (s_winMs < 1000) return;
    Window(wanted);
    s_winMs = s_blockMs = s_gpuMs = 0;
    s_frames = s_gpuFrames = 0;
}

void AutoRes_GpuTime(double ms)
{
    s_gpuMs += ms;
    s_gpuFrames++;
}

int AutoRes_LoweredFrom() { return s_lowered; }
int AutoRes_CurrentScale() { return s_current; }
