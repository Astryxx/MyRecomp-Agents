// MyRecomp - Agents: statically recompiled MySims Agents (USA R6QE69, Europe R5XP69, Japan R5XJ13), a fork of CastawayRecomp
#include "input/dsu.h"
#include "input/wiimote_real.h"
#include "update_check.h"
#include "kernel/paths.h"
#include "log.h"
#include "kernel/host.h"
#include "config.h"
#include "gx/video.h"
#include "cpu/cpu.h"
#include "kernel/memory.h"
#include "game_addrs.h"
#include "kernel/boot.h"
#include "kernel/scheduler.h"
#include "kernel/threads.h"
#include "hw/hw.h"
#include "ios/disc.h"
#include "ios/ios.h"
#include "region.h"
#include "input/input.h"
#include "tas/tas.h"
#include "module/module.h"
#include "ui/i18n.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <atomic>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef __ANDROID__
#include "android/device_info.h"
#include "android/gpu_driver.h"
#include "install/install.h"
#include <android/log.h>
#include <pthread.h>
void Android_InstallAssets();          // kernel/android_app.cpp
void Crash_InstallSignalHandlers();    // kernel/crash_posix.cpp
#endif

void Log_Open(const char* path, bool continueRun);
void NAND_InitSystemFiles();
void Renderer_Init();
void AudioOut_Init();
void Crash_Init();
void Crash_StartWatchdog();
extern bool g_noMessageBox;
extern int g_logLevel;
extern "C" uint32_t g_cfgFrameRate;

static std::string ExeDir() { return Host_ExePath().parent_path().string(); }

// Restarts the game (settings that need a restart): same command line, no launcher.
// Android: an app cannot start itself again (Host_CanRestart). The settings are already saved
// (the settings save each change), and a staged save import waits for the next start, so a
// message asks the player to close the app and open it again.
void App_Restart()
{
    if (!Host_CanRestart())
    {
        LOG_INFO("restart needed: asking the player to close the app and open it again");
        Config_Save();
        // one box at a time on Android, on a plain thread (kernel/host.h)
        if (!g_noMessageBox)
            Host_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "MyRecomp - Agents",
                                      TR("Close the app and open it again to apply this change."));
        return;
    }
    LOG_INFO("restarting");
    // the new process adds to this log instead of starting a new one (log.cpp)
#ifdef _WIN32
    _putenv_s("BKR_RESTARTED", "1");
#else
    setenv("BKR_RESTARTED", "1", 1);
#endif
    if (!Host_Restart("--skip-launcher")) LOG_WARN("restart failed");
    { void Input_StopRumble(); Input_StopRumble(); }
    fflush(nullptr);
    _Exit(0);
}

#ifdef _WIN32
// Laptops with two GPUs: ask the NVIDIA (Optimus) and AMD (PowerXpress) drivers to run the
// game on the dedicated GPU. gx/video.cpp also asks DXGI for the high-performance GPU.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

// Mistakes a first-time player makes before anything can work, explained in plain words.
// SDL3.dll is delay-loaded (CMakeLists.txt), so this runs before any SDL call.
static void CheckHowStarted()
{
    std::filesystem::path exe = Host_ExePath();
    std::wstring dir = exe.parent_path().wstring();
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring lower = dir, ltmp = tmp;
    for (auto* s : { &lower, &ltmp })
        for (auto& c : *s) c = (wchar_t)towlower(c);
    bool missingDll = !std::filesystem::exists(exe.parent_path() / "SDL3.dll");
    // Explorer runs an exe opened inside a zip from a temporary folder (only that file)
    bool fromZip = lower.find(L".zip") != std::wstring::npos || (missingDll && !ltmp.empty() && lower.rfind(ltmp, 0) == 0);
    if (!fromZip && !missingDll) return;
    const wchar_t* msg = fromZip
        ? L"MyRecomp - Agents was started from inside the zip file.\n\n"
          L"Extract the zip first: right-click it, choose \"Extract All...\", and pick a folder you own, "
          L"such as Documents or Desktop. Then start MyRecompAgents.exe from the extracted folder."
        : L"SDL3.dll is missing next to MyRecompAgents.exe.\n\n"
          L"Keep all files from the zip together in one folder (extract the whole zip, not only the exe), "
          L"then start MyRecompAgents.exe again.";
    MessageBoxW(nullptr, msg, L"MyRecomp - Agents", MB_OK | MB_ICONWARNING);
    _Exit(1);
}
#endif

#ifdef __ANDROID__
// Android: SDL_main (at the end of this file) runs this on a thread with a big stack
static int AppMain(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
#ifdef __ANDROID__
    // The back button comes to the program as SDL_SCANCODE_AC_BACK (ui/overlay.cpp). Without this
    // hint, SDL's activity ends the app. Set before SDL starts anything.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
#endif
    Host_SetArgs(argc, argv);
#ifdef _WIN32
    // A windowed program (CMakeLists.txt: /SUBSYSTEM:WINDOWS), so players get no console window.
    // Started from a terminal, the log also goes there; when the output is redirected (tools,
    // tests) the handles are already set and stay as they are.
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN && AttachConsole(ATTACH_PARENT_PROCESS))
    {
        FILE* f = nullptr;
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
    }
    CheckHowStarted();
    // Keep full timer resolution and CPU speed even when the window is minimized or in
    // the background (Windows 11 power throttling would coarsen all waits to ~15.6 ms).
    {
        PROCESS_POWER_THROTTLING_STATE pt{};
        pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        pt.StateMask = 0;
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof(pt));
    }
#else
    // DXVK-native needs the name of the window system before it can create a DXGI factory. A value
    // from the user has priority.
    setenv("DXVK_WSI_DRIVER", "SDL3", 0);
#ifndef __ANDROID__
    // no DXVK log files next to the game (set DXVK_LOG_PATH to get them)
    setenv("DXVK_LOG_PATH", "none", 0);
#endif
#endif
#ifndef __ANDROID__
    // packaging: fill the shader cache that ships with the exe (no window, no game data)
    if (argc == 3 && std::string(argv[1]) == "--precompile-shaders")
    {
        extern int Renderer_PrecompileShaders(const std::string& dir);
        return Renderer_PrecompileShaders(argv[2]) ? 1 : 0;
    }
#endif
    // what the game writes goes to the data folder: %LOCALAPPDATA%\MyRecompAgents, or the exe's
    // folder for a portable install (kernel/paths.cpp)
    Paths_Init();
    std::string root = Paths_Data().string();
    const std::string exeDir = ExeDir();
    {
        const char* restarted = getenv("BKR_RESTARTED");
        const bool continueRun = restarted && std::string(restarted) == "1";
#ifdef __ANDROID__
        // Android: the log goes to the drop folder, where USB and "adb pull" reach it. The data
        // folder is the fallback.
        if (!Host_DropFolder().empty()) Log_Open((Host_DropFolder() / "MyRecompAgents.log").c_str(), continueRun);
        if (Log_FilePath().empty()) Log_Open((root + "/MyRecompAgents.log").c_str(), continueRun);
#else
        Log_Open((root + "/MyRecompAgents.log").c_str(), continueRun);
#endif
        // not passed on to anything this run starts (a later restart sets it again)
#ifdef _WIN32
        _putenv_s("BKR_RESTARTED", "");
#else
        unsetenv("BKR_RESTARTED");
#endif
    }
#ifdef __ANDROID__
    {
        // Crashes in the launcher (a GPU driver that fails in DXVK) are logged too, and they leave
        // the marker of Log_PreviousRunFailed, like crashes in the game (Crash_Init).
        Crash_InstallSignalHandlers();
        Android_LogSystem();
        LOG_INFO("drop folder: {}; log: {}", Host_DropFolder().string(), Log_FilePath());
        // Log_Open took the marker of Fatal and of the crash handler: the UI offers a bug report
        if (Log_FailedRunFoundAtStart()) LOG_WARN("the last run ended with a fatal error or a crash");
        else if (Log_PreviousRunFailed()) LOG_INFO("an earlier failed run has no saved bug report yet");
        // the fonts and licenses from the APK, next to Host_ExePath(), before anything looks there
        Android_InstallAssets();
        // DXVK's d3d11 and dxgi logs go to the drop folder too, for bug reports. A value from the user
        // has priority. DXVK starts its logs anew at each start, so the logs of the last run (perhaps
        // the run that failed) become .previous.log copies first, before anything starts DXVK.
        const std::filesystem::path dxvkLogs = Host_DropFolder().empty() ? Paths_Data() : Host_DropFolder();
        setenv("DXVK_LOG_PATH", dxvkLogs.c_str(), 0);
        // no DXVK_LOG_LEVEL here: DXVK's loggers read it when libmain.so loads, before SDL_main
        Android_KeepPreviousDxvkLogs();
    }
#endif
    // a downloaded update the player chose to install: installed now, before anything is
    // loaded, and the new version started (no return then)
    LOG_INFO("data folder: {} ({}: {})", root, Paths_Portable() ? "portable" : "AppData", Paths_Why());
    Update_InstallPendingAtStart();
    Config_Load(root + "/config.ini");
#ifdef __ANDROID__
    // The Vulkan driver for DXVK: the phone's own or Turnip (android/gpu_driver.cpp). DXVK takes it
    // when it makes its Vulkan instance, so this comes before the launcher or the game makes the
    // first DXGI factory.
    GpuDriver_Load(g_config.gpuDriver, g_config.turnipSysmem);
    {
        // the GPU driver lines of the device summary (Android_LogSystem above ran before the driver)
        const std::string summary = Android_DeviceSummary();
        for (size_t start = 0; start < summary.size();)
        {
            const size_t end = std::min(summary.find('\n', start), summary.size());
            const std::string line = summary.substr(start, end - start);
            if (line.starts_with("GPU driver")) LOG_INFO("device: {}", line);
            start = end + 1;
        }
    }
#endif
    std::string dataDir = g_config.dataDir, isoPath = g_config.isoPath;
    uint32_t watchAddr = 0;
    int profStart = -1, profDur = 0;
    std::string nandDir;   // --nand: separate save data (test runs)
    // command line overrides for this run only (never written to config.ini)
    int fpsOverride = 0;   // --60fps / --120fps
    bool singleCore = false, skipLauncher = false, forceLauncher = false;
    std::string dumpRecomp;   // --dump-recomp DIR: write the generated sources and exit
    bool buildOnly = false;   // --build-module or --target: build the game module if needed, then exit
    std::string buildTarget;  // --target NAME (implies --build-module): the system to build for (module/module.h)
    int scaleOverride = 0;
    for (int i = 1; i < argc; i++)
    {
        std::string a = argv[i];
        if (a == "--data" && i + 1 < argc) dataDir = argv[++i];
        else if (a == "--iso" && i + 1 < argc) isoPath = argv[++i];
        else if (a == "--verbose") g_logLevel = 0;
        else if (a == "--60fps") fpsOverride = 60;
        else if (a == "--120fps") fpsOverride = 120;
        else if (a == "--profile" && i + 2 < argc) { profStart = atoi(argv[++i]); profDur = atoi(argv[++i]); }
        else if (a == "--dump-audio") { extern FILE* g_audioDump; g_audioDump = fopen("audio_dump.raw", "wb"); }
        else if (a == "--shots-start" && i + 1 < argc) { extern uint32_t g_screenshotStart; g_screenshotStart = (uint32_t)atoi(argv[++i]); }
        else if (a == "--dbg-nodepth") { extern int g_dbgNoDepth; g_dbgNoDepth = 1; }
        else if (a == "--dbg-nocull") { extern int g_dbgNoCull; g_dbgNoCull = 1; }
        else if (a == "--watch" && i + 1 < argc) watchAddr = (uint32_t)strtoul(argv[++i], nullptr, 16);
        else if (a == "--capture" && i + 1 < argc) { extern uint32_t g_captureFrame; g_captureFrame = (uint32_t)atoi(argv[++i]); }
        else if (a == "--nobox") g_noMessageBox = true;
        else if (a == "--profile-gx") { extern bool g_profileGX; g_profileGX = true; }
        else if (a == "--single-core") singleCore = true;
        else if (a == "--skip-launcher") skipLauncher = true;
        else if (a == "--launcher") forceLauncher = true;
        else if (a == "--dump-recomp" && i + 1 < argc) { dumpRecomp = argv[++i]; skipLauncher = true; }
        else if (a == "--build-module") { buildOnly = skipLauncher = true; }
#ifndef __ANDROID__   // the phone builds nothing
        else if (a == "--target")
        {
            // After Module_SetBuildTarget the checks look at the module of that target, and
            // Module_Load would still load the one of this exe: so --target only builds.
            if (i + 1 >= argc) FATAL("--target needs a name, for example: --build-module --target android-arm64");
            buildTarget = argv[++i];
            buildOnly = skipLauncher = true;
        }
#endif
        else if (a == "--dump-textures") { extern std::atomic<bool> g_dumpTextures; g_dumpTextures = true; }
        else if (a == "--script" && i + 1 < argc) Input_LoadScript(argv[++i]);
        else if (a == "--control" && i + 1 < argc) Control_Start(atoi(argv[++i]));   // input/control.cpp (test runs)
        else if (a == "--tas" && i + 1 < argc) Tas_Load(argv[++i]);
        else if (a == "--telemetry" && i + 1 < argc) Tas_SetTelemetry(argv[++i]);
        else if (a == "--nand" && i + 1 < argc) nandDir = argv[++i];
        else if (a == "--mute") { extern bool g_audioMute; g_audioMute = true; }
        else if (a == "--scale" && i + 1 < argc) scaleOverride = std::clamp(atoi(argv[++i]), 1, 8);
        else if (a == "--shots" && i + 1 < argc) { extern int g_screenshotEvery; g_screenshotEvery = atoi(argv[++i]); }
    }
#ifndef __ANDROID__
    // --target selects what --build-module builds, for example the game code of the Android version
    if (!buildTarget.empty() && !Module_SetBuildTarget(buildTarget.c_str()))
        FATAL("--target {}: unknown target. Use android-arm64 or host.", buildTarget);
#endif
    // Default locations: <data folder>/game/..., then next to the exe or the repo layout
    auto pick = [&](std::string& v, const char* rel) {
        if (!v.empty()) return;
        for (std::string base : { root, exeDir, exeDir + "/..", exeDir + "/../..", exeDir + "/../../.." })
        {
            std::filesystem::path p = std::filesystem::path(base) / rel;
            if (std::filesystem::exists(p)) { v = std::filesystem::weakly_canonical(p).string(); return; }
        }
    };
    pick(dataDir, "game/extracted/DATA");
    if (isoPath.empty())
    {
        // any disc image in game/ in the data folder, next to the exe or the repo root
        for (std::string b : { root, exeDir, exeDir + "/..", exeDir + "/../.." })
        {
            std::error_code ec;
            for (auto& e : std::filesystem::directory_iterator(std::filesystem::path(b) / "game", ec))
            {
                auto ext = e.path().extension().string();
                if (ext == ".iso" || ext == ".ISO") { isoPath = e.path().string(); break; }
            }
            if (!isoPath.empty()) break;
        }
    }
#ifdef __ANDROID__
    // Android: a disc image that the player put in the drop folder (USB, adb push); the newest one
    // of a supported release when there are several
    if (isoPath.empty())
    {
        isoPath = Install_FindImage(Host_DropFolder());
        if (!isoPath.empty()) LOG_INFO("disc image in the drop folder: {}", isoPath);
    }
#endif

    // Installations go to game/ in the data folder. A portable program in out/ or out/<system>
    // uses game/ of the repository. The launcher changes this path if the player selects a
    // different data folder at the first start.
    std::filesystem::path gameDir = std::filesystem::path(root) / "game";
    for (const char* up : { "..", "../.." })
        if (Paths_Portable() && !std::filesystem::exists(gameDir) && std::filesystem::exists(std::filesystem::path(exeDir) / up / "game"))
            gameDir = std::filesystem::weakly_canonical(std::filesystem::path(exeDir) / up / "game");
    std::filesystem::path installDest = gameDir / "extracted" / "DATA";

    // Launcher on every start (settings, install / repair the game data); TAS runs,
    // --skip-launcher (test scripts) and restarts from the in-game settings go straight to
    // the game. --nobox only suppresses message boxes and dialogs.
    //
    // "Skip the launcher" (F1 > System > Start-up): straight into the game once it is installed and
    // its code is built for this exe. The launcher still opens when there is something to install or
    // build (it shows the progress), with --launcher, or while Shift is held at start.
    Dsu_Apply();               // DSU motion client, when on in [DSU]
    RealRemote_Apply();        // real Wii Remotes, when on in [WiiRemote]
    Update_CheckAtStartup();   // background; the launcher and the overlay show the result
#ifdef __ANDROID__
    // The phone cannot build the game code. The PC builds it (--build-module --target
    // android-arm64), and the player puts the .mrmodule file in the drop folder. It is imported
    // here, before the check below can skip the launcher.
    std::string importMessage;
    if (!dataDir.empty())
    {
        std::string error;
        if (Region_Select(Release_InstalledId(dataDir), error))
        {
            const bool imported = Module_ImportFromDropFolder(root, dataDir, importMessage);
            if (!importMessage.empty()) LOG_INFO("game code import: {}", importMessage);
            else if (!imported) LOG_INFO("game code import: no game code file in the drop folder");
        }
    }
#endif
    if (!skipLauncher && !forceLauncher && g_config.skipLauncher && !Input_ScriptActive())
    {
        bool shift = false;
#ifdef _WIN32
        shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
#endif
        std::string why = "not installed";
        std::string regionError;   // the build check needs the release's addresses (as in the launcher)
        bool ready = !dataDir.empty() && Region_Select(Release_InstalledId(dataDir), regionError);
#ifndef BKR_STATIC_GAME
        if (ready) ready = Module_UpToDate(root, dataDir, why);
#endif
        if (shift) LOG_INFO("Shift held: opening the launcher");
        else if (!ready) LOG_INFO("opening the launcher: {}", why);
        else { LOG_INFO("skipping the launcher (setting)"); skipLauncher = true; }
    }
    if (!Input_ScriptActive() && !skipLauncher)
    {
#ifdef __ANDROID__
        // the launcher makes the first D3D11 device: a crash or a hang there leaves the marker for
        // the next start (android/gpu_driver.h)
        GpuDriver_MarkStarting();
#endif
        extern bool Launcher_Run(std::string& dataDir, const std::string& isoPath, const std::filesystem::path& installDest);
        if (!Launcher_Run(dataDir, isoPath, installDest)) return 0;
        root = Paths_Data().string();   // the first-run portable choice may have changed it
    }

    g_cfgFrameRate = fpsOverride ? fpsOverride : g_config.frameRate >= 120 ? 120 : g_config.frameRate >= 60 ? 60 : 30;
    { extern bool g_gpuThread; g_gpuThread = g_config.gpuThread && !singleCore; }
    g_videoConfig.internalScale = scaleOverride ? scaleOverride : g_config.internalScale;
    g_videoConfig.msaa = g_config.msaa;
    g_videoConfig.windowWidth = g_config.windowWidth;
    g_videoConfig.windowHeight = g_config.windowHeight;
    g_videoConfig.fullscreen = g_config.fullscreen;
#ifdef __ANDROID__
    g_videoConfig.fullscreen = true;   // a phone shows the app on the whole screen
#endif
    g_videoConfig.vsync = g_config.vsync;
    g_videoConfig.widescreen = g_config.widescreen;
    LOG_INFO("MyRecomp - Agents starting; data={} iso={} fps={} scale={}", dataDir, isoPath, g_cfgFrameRate, g_videoConfig.internalScale);
    if (dataDir.empty())
    {
        // no launcher (restart, --skip-launcher): installing needs the launcher's window
#ifdef __ANDROID__
        // the player cannot reach the drop folder without a PC: the launcher's file picker installs
        FATAL("Game data not installed. Open the app again and install the game with \"Install from disc image...\".");
#else
        FATAL("Game data not installed. Start the game once normally to install it from your disc image, "
              "or run out/bkr_install <disc image> game/<game ID> (see README).");
#endif
    }

    {
        std::string error;
        if (!Region_Select(Release_InstalledId(dataDir), error)) FATAL("Cannot start the game: {}", error);
        if (!dumpRecomp.empty())
        {
            if (!Module_DumpSources(dataDir, dumpRecomp, error)) FATAL("--dump-recomp: {}", error);
            return 0;
        }
#ifdef BKR_STATIC_GAME
        const PPCRegionCode* code = Region_StaticCode(error);
#else
        // The game code, built on this PC from the installed main.dol (the launcher builds it
        // with a progress screen; without the launcher, e.g. test runs, it is built here).
        std::string why;
        if (!Module_UpToDate(root, dataDir, why))
        {
#ifdef __ANDROID__
            // the phone cannot build it: explain the step on the PC
            const std::string id = Release_InstalledId(dataDir);
            FATAL("The game code for this phone is missing or out of date ({}).\n\n"
                  "The phone cannot build it. On your PC, run:\n"
                  "MyRecompAgents --build-module --target android-arm64\n\n"
                  "This makes the file MyRecompAgents-{}-android-arm64.mrmodule in the data folder of the PC version. "
                  "Copy that file to the phone, open the app again and choose the file with \"Import game code...\".{}",
                  why, id, importMessage.empty() ? "" : "\n\nLast import: " + importMessage);
#else
            LOG_INFO("building the game code ({})", why);
            ModuleProgress progress;
            if (!Module_Build(root, dataDir, progress, error))
            {
                if (buildTarget == "android-arm64") FATAL("Could not build the game code for Android:\n\n{}", error);
                FATAL("Could not build the game for your PC:\n\n{}", error);
            }
#endif
        }
        else
            LOG_INFO("game code is up to date");
        if (buildOnly)
        {
#ifndef __ANDROID__
            if (buildTarget == "android-arm64")
            {
                // the file that the player copies to the phone; the bare path on stdout is for scripts
                const std::string file = Module_AndroidFilePath(root).string();
                LOG_INFO("game code for Android: {} (move it to the phone and select it with Import game code..., see docs/android.md)", file);
                std::printf("%s\n", file.c_str());
                std::fflush(stdout);
            }
#endif
            return 0;
        }
        const PPCRegionCode* code = Module_Load(root, error);
#endif
        if (!code || !Region_UseCode(code, error)) FATAL("Cannot start the game: {}", error);
    }
    if (!Memory_Init()) FATAL("memory init failed");
    Crash_Init();
    Cpu_Init();
    Sched_Init();
    Threads_Init();
    HW_Init();
    Renderer_Init();
    AudioOut_Init();
    { extern bool g_gpuThread; if (g_gpuThread) GX_StartThread(); }
    if (!Disc_Open(dataDir, isoPath)) FATAL("cannot open disc data");
    std::string nand = nandDir.empty() ? root + "/nand" : nandDir;
    std::filesystem::create_directories(nand);
    {
        extern std::string g_nandDir, g_appRoot;
        void SaveTransfer_ApplyPending();
        g_nandDir = nand;
        g_appRoot = root;
        // test aids: BKR_SAVE_IMPORT=<folder> stages an import as the F1 button does;
        // BKR_SAVE_EXPORT=<Dolphin user folder> exports (both logged)
        std::string msg;
        bool SaveTransfer_StageImport(const std::string&, std::string&);
        bool SaveTransfer_Export(const std::string&, std::string&);
        if (const char* imp = getenv("BKR_SAVE_IMPORT")) { SaveTransfer_StageImport(imp, msg); LOG_INFO("BKR_SAVE_IMPORT: {}", msg); }
        SaveTransfer_ApplyPending();   // a save import from F1 > System > Save data (before the NAND opens)
        void QuickStart_Init();
        if (!Input_ScriptActive()) QuickStart_Init();   // scripted runs keep the full boot
        if (const char* exp = getenv("BKR_SAVE_EXPORT")) { SaveTransfer_Export(exp, msg); LOG_INFO("BKR_SAVE_EXPORT: {}", msg); }
    }
    IOS_Init(nand);
    NAND_InitSystemFiles();

    uint32_t entry = Boot_Setup(dataDir);
    if (watchAddr) { extern void Crash_SetWatch(uint32_t); Crash_SetWatch(watchAddr); }
    if (!entry) FATAL("boot failed");
    if (g_cfgFrameRate != 30)
    {
        // The game's frame limiter (FrameTimer_Update 0x803C2BA0) waits until 33.33 ms have
        // passed since the last frame. FrameTimer_ctor copies its target from this float
        // (FrameLimiterTargetMs, used nowhere else), so 16.67 ms here gives 60 fps (8.33: 120).
        // Game time follows real time either way.
        float t = 1000.0f / (float)g_cfgFrameRate;
        uint32_t bits;
        memcpy(&bits, &t, 4);
        uint32_t target = GameAddr(GA::FrameLimiterTargetMs);
        if (Read32(target) == 0x42055555) Write32(target, bits);
        else LOG_ERROR("{} fps: frame limiter constant not found; staying at 30 fps", g_cfgFrameRate);
    }
    Crash_StartWatchdog();
    {
        // The game thread runs the interrupt handlers of the Wii (audio DMA, VI, GX). On a PC with
        // few cores, it competes with the GX thread and the driver threads. If it wakes too late,
        // the audio callback of the game misses its 5 ms block, and the hardware repeats the old
        // block. "Above normal" is not sufficient, because Windows gives normal threads a higher
        // priority when they wake. The frame limiter sleeps for most of the time, so the GX thread
        // gets sufficient time. BKR_GAME_PRIO=normal|above|highest changes the priority.
        const char* gp = getenv("BKR_GAME_PRIO");
        std::string v = gp ? gp : "highest";
        if (v == "above") Host_SetThreadPriority(HostPriority::AboveNormal);
        else if (v == "highest") Host_SetThreadPriority(HostPriority::Highest);
        LOG_INFO("game thread priority: {}", v);
    }
    if (profStart >= 0) { extern void Crash_StartProfiler(int, int); Crash_StartProfiler(profStart, profDur); }
    Threads_RunMain(entry);
    return 0;
}

#ifdef __ANDROID__
// SDL's Java activity loads libmain.so and calls SDL_main on its own thread, which has a small
// stack. The main guest thread runs on the stack of the host thread (kernel/threads.cpp), and
// the Windows build gives it 256 MiB (/STACK:268435456). So the program runs on a new thread with
// a 256 MiB stack (reserved; the system gives memory to the pages in use only). SDL treats the
// thread that starts its video subsystem as its main thread, so SDL works from that thread.
extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv)
{
    struct Start
    {
        int argc;
        char** argv;
        int result;
    } start{ argc, argv, 1 };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, (size_t)256 << 20);
    pthread_t thread;
    const int err = pthread_create(
        &thread, &attr,
        [](void* p) -> void* {
            Start* s = (Start*)p;
            Host_SetThreadName("game-main");
            s->result = AppMain(s->argc, s->argv);
            return nullptr;
        },
        &start);
    pthread_attr_destroy(&attr);
    if (err != 0)
    {
        __android_log_print(ANDROID_LOG_ERROR, "MyRecompAgents", "cannot start the main thread (%s)", strerror(err));
        return 1;
    }
    pthread_join(thread, nullptr);
    return start.result;
}
#endif
