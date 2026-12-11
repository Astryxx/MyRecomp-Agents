#pragma once
#include <string>
#include "input/bindings.h"

// Android has other defaults for some settings: a phone has a fixed screen, a slower graphics
// chip, and a touch screen instead of a keyboard and a mouse.
#ifdef __ANDROID__
inline constexpr bool kAndroidDefaults = true;
#else
inline constexpr bool kAndroidDefaults = false;
#endif

// User settings loaded from config.ini next to the executable (created with
// defaults on first run). Command line options override them.
struct Config
{
    // [Video]
    int internalScale = kAndroidDefaults ? 2 : 0;   // 0 = Auto (window size, the PC default); else the EFB multiplier (1 = 640x528)
    int msaa = 1;                // anti-aliasing samples: 1 (off), 2, 4, 8
    int frameRate = 30;          // 30 (as on a Wii), 60 or 120: the game's frame limiter target
    int windowWidth = 1280;
    int windowHeight = 720;
    bool fullscreen = kAndroidDefaults;   // Android: always (the setting is not shown)
    bool vsync = kAndroidDefaults;
    bool widescreen = true;
    bool ultrawide = false;      // wider windows than 16:9 show more at the sides, HUD kept at 16:9 (kernel/ultrawide.cpp)
    int fovPercent = 100;        // the game camera's field of view in percent of its own (kernel/fov.cpp)
    bool pal50 = false;              // European release's video at 50 Hz (Dolphin's PAL60 off)
    int anisotropy = 1;          // forced anisotropic filtering (1 = as the game sets it)
    bool fxaa = false;           // post-processing: FXAA edge smoothing (gx/postfx.cpp)
    int sharpen = 0;             // post-processing: sharpening strength 0..100 (0 = off)
    bool autoResolution = true;  // lower the internal resolution while the GPU falls behind (gx/auto_res.cpp)
    bool asyncShaders = true;    // compile new shaders in the background (no hitches)
    bool copyFilter = false;     // console copy filter on the XFB copy (softer, like a Wii); off = sharp
    bool gpuThread = true;       // GX processing/rendering on its own thread
    bool gpuPowerSaving = false; // render on the integrated GPU of a two-GPU PC (default: the fastest)
    bool texturePack = true;     // load Dolphin-format custom textures if present
    std::string texturePackDir;  // empty: <exe>/textures, game/textures, Dolphin's Load/Textures
    bool showFps = false;        // frame-rate counter in a corner of the window
    int fpsCorner = 0;           // 0 top left, 1 top right
    int fpsSize = 100;           // counter size in percent (50..300) of the window-scaled text
    int menuSize = 100;          // F1 menu and overlay size in percent (50..200) of the automatic size
    bool startHint = true;       // "Press F1 for settings" for the first seconds of play
    // [Video], Android only: the Vulkan driver that DXVK uses (android/gpu_driver.cpp)
    std::string gpuDriver = "auto";  // "auto", "turnip" (included in the app) or "system" (the phone's own)
    bool turnipSysmem = false;       // Turnip renders without its tile memory (TU_DEBUG=sysmem)
    // [System]
    int language = 1;                // Wii IPL.LNG: 0 ja, 1 en, 2 de, 3 fr, 4 es, 5 it, 6 nl
    bool pauseOnFocusLoss = false;   // freeze the game while the window is in the background
    bool quickStart = false;         // skip the EA logo and intro movies (kernel/quick_start.cpp)
    bool skipLauncher = false;       // start straight into the game once it is installed (Shift opens the launcher)
    // [Updates]
    bool updateCheck = true;         // look for a newer release on GitHub at start
    std::string updateSkipVersion;   // release tag the player chose to skip
    // [Enhancements]: changes to the game itself, off by default (kernel/enhancements.cpp)
    bool unlockArcade = false;       // the arcade machine offers every minigame
    bool unlockEverything = false;   // the game's own UnlockEverything: the arcade and every build item
    bool travelStoryPlaces = false;  // after the story: the HQ Harrier and F1 travel to the story places (kernel/travel.cpp)
    // [Audio]
    int masterVolume = 100;          // 0..100, on top of the game's own music/effects/voice options
    std::string audioDevice;         // output device name (SDL's); empty = the system default
    bool audioSwap = false;          // swap the left and right channels
    // [Input]
    bool rumble = true;
    int mouseCameraSpeed = 100;      // percent: how far the camera turns for a mouse movement (input/mouse_camera.cpp)
    bool mouseCameraInvertY = false; // moving the mouse up tilts the camera the other way
    // [Input], Android only: on-screen touch controls (input/touch_controls.cpp)
    bool touchControls = kAndroidDefaults;
    int touchOpacity = 60;           // percent, 10..100
    int touchScale = 100;            // percent, 50..150
    bool touchTapA = true;           // a short tap on a free part of the screen also presses A
    // [WiiRemote]: real Wii Remotes over Bluetooth or a DolphinBar (input/wiimote_real.cpp).
    // Android: off, because apps cannot use a Wii Remote over Bluetooth there.
    bool realRemote = !kAndroidDefaults;
    bool sensorBarAbove = true;      // where the sensor bar sits: above or below the screen
    // [DSU]: motion controllers over the cemuhook protocol (input/dsu.cpp)
    bool dsuEnabled = false;
    std::string dsuServer = "127.0.0.1:26760";
    int dsuSlot = 1;                 // 1..4
    bool dsuButtons = true;          // its buttons and sticks work as a gamepad
    bool dsuInvertY = false;         // turn the sticks' up and down over (apps that send them the other way)
    bool dsuPointer = true;          // its gyro moves the Wii Remote pointer
    int dsuPointerSpeed = 100;       // percent
    bool dsuMotion = true;           // its accelerometer is the Wii Remote's (shakes)
    // [Gamepad] / [Keyboard]: per game button (input/bindings.cpp kControls), a gamepad button
    // name and a comma-separated key list; empty means the default
    std::string padBind[kControlCount];
    std::string keyBind[kControlCount];
    // [Paths]
    std::string dataDir;
    std::string isoPath;
};

extern Config g_config;


// Loads config.ini (writing the defaults if it does not exist) and remembers its path.
void Config_Load(const std::string& path);
// Writes the current g_config back to config.ini (with comments).
bool Config_Save();
const std::string& Config_Path();
std::string Config_Text(const Config& c);
