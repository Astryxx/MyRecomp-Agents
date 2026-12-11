#include "config.h"
#include "log.h"
#include "input/bindings.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#endif

Config g_config;
static std::string s_path;

static const char* const kLanguages[] = { "japanese", "english", "german", "french", "spanish", "italian", "dutch" };

static const char* Bool(bool b) { return b ? "true" : "false"; }

// The whole file, with comments, for the given settings (written on first run and
// whenever the launcher or the in-game settings change something).
std::string Config_Text(const Config& c)
{
    std::string s;
    s += "; Settings of MyRecomp - Agents. You can also change them in the launcher and in the game (F1)\n\n";
    s += "[Video]\n";
    s += "; internal resolution: 0 = Auto (at least the size of the window), or a factor (1 = 640x528, 3 = 1920x1584)\n";
    s += std::format("internal_scale = {}\n", c.internalScale);
    s += "; decrease the internal resolution while the graphics card is too slow\n";
    s += std::format("auto_resolution = {}\n", Bool(c.autoResolution));
    s += "; anti-aliasing (MSAA): 1 (off), 2, 4 or 8 samples\n";
    s += std::format("msaa = {}\n", c.msaa);
    s += "; frame rate: 30 (as on a Wii), 60 or 120. The game speed does not change\n";
    s += std::format("frame_rate = {}\n", c.frameRate);
    s += std::format("window_width = {}\nwindow_height = {}\n", c.windowWidth, c.windowHeight);
    s += "; F11 or Alt+Enter also changes between fullscreen and window\n";
    s += std::format("fullscreen = {}\nvsync = {}\nwidescreen = {}\n", Bool(c.fullscreen), Bool(c.vsync), Bool(c.widescreen));
    s += "; show more of the world at the sides of a window wider than 16:9. Off: black bars\n";
    s += std::format("ultrawide = {}\n", Bool(c.ultrawide));
    s += "; field of view in percent, 75-150 (100 = as on a Wii)\n";
    s += std::format("fov_percent = {}\n", c.fovPercent);
    s += "; European disc: interlaced video at 50 Hz. Off: progressive video at 60 Hz (PAL60)\n";
    s += std::format("pal_50hz = {}\n", Bool(c.pal50));
    s += "; anisotropic texture filter: 1 (off), 2, 4, 8 or 16\n";
    s += std::format("anisotropy = {}\n", c.anisotropy);
    s += "; post-processing: FXAA, and sharpening from 0 (off) to 100\n";
    s += std::format("fxaa = {}\nsharpen = {}\n", Bool(c.fxaa), c.sharpen);
    s += "; use a separate CPU thread for graphics\n";
    s += std::format("gpu_thread = {}\n", Bool(c.gpuThread));
    s += "; graphics card: high_performance (dedicated) or power_saving (integrated)\n";
    s += std::format("gpu = {}\n", c.gpuPowerSaving ? "power_saving" : "high_performance");
    s += "; compile new shaders in the background. Objects can appear some frames late\n";
    s += std::format("async_shaders = {}\n", Bool(c.asyncShaders));
    s += "; blend each line with the lines above and below, as on a Wii. Off: sharper picture\n";
    s += std::format("copy_filter = {}\n", Bool(c.copyFilter));
    s += "; texture packs in the format of Dolphin: <dir>/<game ID>/**/tex1_*.png|dds. If the folder is empty,\n";
    s += "; the program looks in textures/ in the data folder and the program folder, in game/textures, and\n";
    s += "; in Documents/Dolphin Emulator/Load/Textures\n";
    s += std::format("texture_pack = {}\ntexture_pack_dir = {}\n", Bool(c.texturePack), c.texturePackDir);
    s += "; frame rate counter: top_left or top_right, size in percent (50-300)\n";
    s += std::format("show_fps = {}\nfps_position = {}\nfps_size = {}\n", Bool(c.showFps),
                     c.fpsCorner == 1 ? "top_right" : "top_left", c.fpsSize);
    s += "; size of the menu and the overlays in percent of the automatic size (50-200)\n";
    s += std::format("menu_size = {}\n", c.menuSize);
    s += "; show \"Press F1 for settings\" at the start of the game\n";
    s += std::format("start_hint = {}\n", Bool(c.startHint));
#ifdef __ANDROID__
    s += "; GPU driver: auto, turnip (included in the app) or system (the driver of the phone). auto uses the\n";
    s += "; driver of the phone if it has all that DXVK needs, else Turnip on Adreno GPUs\n";
    s += "; turnip_sysmem: Turnip renders without its tile memory. It is slower; try it if the picture has errors\n";
    s += std::format("gpu_driver = {}\nturnip_sysmem = {}\n", c.gpuDriver, Bool(c.turnipSysmem));
#endif
    s += "\n";
    s += "[System]\n";
    s += "; english, german, french, spanish, italian, dutch or japanese\n";
    s += std::format("language = {}\n", kLanguages[std::clamp(c.language, 0, 6)]);
    s += "; pause the game while its window is in the background\n";
    s += std::format("pause_on_focus_loss = {}\n", Bool(c.pauseOnFocusLoss));
    s += "; skip the EA logo and the intro comic\n";
    s += std::format("quick_start = {}\n", Bool(c.quickStart));
    s += "; start the game without the launcher. To open the launcher, hold Shift at the start\n";
    s += std::format("skip_launcher = {}\n\n", Bool(c.skipLauncher));
    s += "[Updates]\n";
    s += "; look for a new release on GitHub at the start (one request to api.github.com)\n";
    s += std::format("check_at_startup = {}\n", Bool(c.updateCheck));
    s += "; the release that \"Skip this version\" ignores\n";
    s += std::format("skip_version = {}\n\n", c.updateSkipVersion);
    s += "[Enhancements]\n";
    s += "; unlock all arcade minigames\n";
    s += std::format("unlock_arcade = {}\n", Bool(c.unlockArcade));
    s += "; unlock all arcade minigames and all build-mode items\n";
    s += std::format("unlock_everything = {}\n", Bool(c.unlockEverything));
    s += "; after the story: travel to Zoe's mansion, the temple and the ski lodge\n";
    s += std::format("travel_story_places = {}\n\n", Bool(c.travelStoryPlaces));
    s += "[Audio]\n";
    s += "; volume, 0-100. The Options menu of the game has separate volumes for music, effects and voices\n";
    s += std::format("master_volume = {}\n", c.masterVolume);
    s += "; name of the output device, as in F1 > Audio. Empty: the default device of the system\n";
    s += std::format("device = {}\n", c.audioDevice);
    s += "; exchange the left and right channels\n";
    s += std::format("swap_channels = {}\n\n", Bool(c.audioSwap));
    s += "[Input]\n";
    s += std::format("rumble = {}\n", Bool(c.rumble));
    s += "; to turn the camera, hold the camera_drag key ([Keyboard]) and move the mouse. Speed in percent (25-300)\n";
    s += std::format("mouse_camera_speed = {}\nmouse_camera_invert_y = {}\n", c.mouseCameraSpeed, Bool(c.mouseCameraInvertY));
#ifdef __ANDROID__
    s += "; on-screen touch controls. opacity: 10-100 percent. scale: size, 50-150 percent. tap_a: a short tap\n";
    s += "; where there is no button moves the pointer there and presses A\n";
    s += std::format("touch_controls = {}\ntouch_opacity = {}\ntouch_scale = {}\ntouch_tap_a = {}\n", Bool(c.touchControls),
                     c.touchOpacity, c.touchScale, Bool(c.touchTapA));
#endif
    s += "\n[WiiRemote]\n";
    s += "; real_remote: use a Wii Remote and Nunchuk over Bluetooth (pair it in F1 > Input), or a Mayflash\n";
    s += "; DolphinBar in mode 4. sensor_bar: above or below the screen\n";
    s += std::format("real_remote = {}\nsensor_bar = {}\n", Bool(c.realRemote), c.sensorBarAbove ? "above" : "below");
    s += "\n[DSU]\n";
    s += "; motion controllers through a DSU server: DS4Windows, BetterJoy, SteamDeckGyroDSU or a phone app\n";
    s += "; server: address:port. slot: 1-4. buttons: use the buttons and sticks as a gamepad\n";
    s += "; invert_stick_y: for apps that send inverted sticks. pointer: the gyro moves the pointer (speed in percent)\n";
    s += "; motion: the accelerometer replaces the accelerometer of the Wii Remote\n";
    s += std::format("enabled = {}\nserver = {}\nslot = {}\nbuttons = {}\ninvert_stick_y = {}\npointer = {}\npointer_speed = {}\nmotion = {}\n",
                     Bool(c.dsuEnabled), c.dsuServer, c.dsuSlot, Bool(c.dsuButtons), Bool(c.dsuInvertY), Bool(c.dsuPointer), c.dsuPointerSpeed,
                     Bool(c.dsuMotion));
    s += "\n[Gamepad]\n";
    s += "; gamepad button for each Wii button: a b x y back guide start leftstick rightstick leftshoulder\n";
    s += "; rightshoulder dpup dpdown dpleft dpright none. The names are positions: a is the bottom button.\n";
    s += "; The left stick moves the Sim, and the right stick moves the pointer.\n";
    for (int i = 0; i < kControlCount; i++) s += std::format("{} = {}\n", kControls[i].key, Binding_Pad(i));
    s += "\n[Keyboard]\n";
    s += "; keys and mouse buttons, separated by commas: A-Z 0-9 F2-F10 F12 SPACE ENTER BACKSPACE TAB ESCAPE\n";
    s += "; LSHIFT RSHIFT LCTRL RCTRL LALT RALT UP DOWN LEFT RIGHT INSERT DELETE HOME_KEY END PAGEUP\n";
    s += "; PAGEDOWN NUMPAD0-NUMPAD9 MOUSE1 (left) MOUSE2 (right) MOUSE3 (middle) MOUSE4 MOUSE5 NONE.\n";
    s += "; Fixed keys: WASD moves the Sim, IJKL moves the pointer, E shakes the Wii Remote, Q shakes the\n";
    s += "; Nunchuk. home opens the quit prompt. reset is the Reset button of the console.\n";
    for (int i = 0; i < kControlCount; i++) s += std::format("{} = {}\n", kControls[i].key, Binding_Keys(i));
    s += "\n[Paths]\n";
    s += "; game data folder and disc image. Empty: the program looks in game/ in the data folder and the program folder\n";
    s += std::format("data = {}\niso = {}\n", c.dataDir, c.isoPath);
    return s;
}

const std::string& Config_Path() { return s_path; }

bool Config_Save()
{
    if (s_path.empty()) return false;
    // write-then-rename so a crash never leaves a truncated file
    std::string tmp = s_path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { LOG_WARN("config: cannot write {}", tmp); return false; }
    std::string text = Config_Text(g_config);
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    std::error_code ec;
    if (ok) std::filesystem::rename(tmp, s_path, ec);   // replaces config.ini in one step
    ok = ok && !ec;
    if (!ok) LOG_WARN("config: cannot save {}", s_path);
    return ok;
}

static std::string Trim(std::string s)
{
    auto ws = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && ws(s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && ws(s[i])) i++;
    return s.substr(i);
}

static std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

static bool ParseBool(const std::string& v)
{
    std::string l = Lower(v);
    return l == "1" || l == "true" || l == "yes" || l == "on";
}

static int ParseLanguage(const std::string& v)
{
    std::string l = Lower(v);
    for (int i = 0; i < 7; i++)
        if (l == kLanguages[i]) return i;
    if (!l.empty() && isdigit((unsigned char)l[0])) return std::clamp(atoi(l.c_str()), 0, 6);
    LOG_WARN("config: unknown language '{}', using english", v);
    return 1;
}

#ifdef __ANDROID__
static std::string ParseGpuDriver(const std::string& v)
{
    const std::string l = Lower(v);
    if (l == "auto" || l == "turnip" || l == "system") return l;
    LOG_WARN("config: unknown gpu_driver '{}', using auto", v);
    return "auto";
}
#endif

void Config_Load(const std::string& path)
{
    s_path = path;
    std::ifstream f(path);
    if (!f)
    {
        Config_Save();   // first run: write the defaults
        return;
    }
    std::string line, section;
    while (std::getline(f, line))
    {
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[')
        {
            section = Lower(Trim(line.substr(1, line.find(']') - 1)));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = Lower(Trim(line.substr(0, eq)));
        std::string val = Trim(line.substr(eq + 1));
        Config& c = g_config;
        if (section == "video")
        {
            if (key == "internal_scale") c.internalScale = std::clamp(atoi(val.c_str()), 0, 8);
            else if (key == "auto_resolution") c.autoResolution = ParseBool(val);
            else if (key == "msaa") { int n = atoi(val.c_str()); c.msaa = n >= 8 ? 8 : n >= 4 ? 4 : n >= 2 ? 2 : 1; }
            else if (key == "frame_rate") { const int v = atoi(val.c_str()); c.frameRate = v >= 120 ? 120 : v >= 60 ? 60 : 30; }
            else if (key == "window_width") c.windowWidth = std::max(320, atoi(val.c_str()));
            else if (key == "window_height") c.windowHeight = std::max(240, atoi(val.c_str()));
            else if (key == "fullscreen") c.fullscreen = kAndroidDefaults || ParseBool(val);   // Android: always
            else if (key == "vsync") c.vsync = ParseBool(val);
            else if (key == "widescreen") c.widescreen = ParseBool(val);
            else if (key == "pal_50hz") c.pal50 = ParseBool(val);
            else if (key == "texture_pack") c.texturePack = ParseBool(val);
            else if (key == "gpu_thread") c.gpuThread = ParseBool(val);
            else if (key == "gpu") c.gpuPowerSaving = Lower(val) == "power_saving";
            else if (key == "async_shaders") c.asyncShaders = ParseBool(val);
            else if (key == "copy_filter") c.copyFilter = ParseBool(val);
            else if (key == "anisotropy") c.anisotropy = std::clamp(atoi(val.c_str()), 1, 16);
            else if (key == "fxaa") c.fxaa = ParseBool(val);
            else if (key == "sharpen") c.sharpen = std::clamp(atoi(val.c_str()), 0, 100);
            else if (key == "ultrawide") c.ultrawide = ParseBool(val);
            else if (key == "fov_percent") c.fovPercent = std::clamp(atoi(val.c_str()), 75, 150);
            else if (key == "texture_pack_dir") c.texturePackDir = val;
            else if (key == "show_fps") c.showFps = ParseBool(val);
            else if (key == "fps_position") c.fpsCorner = Lower(val) == "top_right" ? 1 : 0;
            else if (key == "fps_size") c.fpsSize = std::clamp(atoi(val.c_str()), 50, 300);
            else if (key == "menu_size") c.menuSize = std::clamp(atoi(val.c_str()), 50, 200);
            else if (key == "start_hint") c.startHint = ParseBool(val);
#ifdef __ANDROID__
            else if (key == "gpu_driver") c.gpuDriver = ParseGpuDriver(val);
            else if (key == "turnip_sysmem") c.turnipSysmem = ParseBool(val);
#endif
        }
        else if (section == "system")
        {
            if (key == "language") c.language = ParseLanguage(val);
            else if (key == "pause_on_focus_loss") c.pauseOnFocusLoss = ParseBool(val);
            else if (key == "quick_start") c.quickStart = ParseBool(val);
            else if (key == "skip_launcher") c.skipLauncher = ParseBool(val);
        }
        else if (section == "wiiremote")
        {
            // Android: always off (a config.ini from a PC cannot turn it on; the setting is not shown)
            if (key == "real_remote") c.realRemote = !kAndroidDefaults && ParseBool(val);
            else if (key == "sensor_bar") c.sensorBarAbove = Lower(val) != "below";
        }
        else if (section == "dsu")
        {
            if (key == "enabled") c.dsuEnabled = ParseBool(val);
            else if (key == "server") c.dsuServer = val.empty() ? "127.0.0.1:26760" : val;
            else if (key == "slot") c.dsuSlot = std::clamp(atoi(val.c_str()), 1, 4);
            else if (key == "buttons") c.dsuButtons = ParseBool(val);
            else if (key == "invert_stick_y") c.dsuInvertY = ParseBool(val);
            else if (key == "pointer") c.dsuPointer = ParseBool(val);
            else if (key == "pointer_speed") c.dsuPointerSpeed = std::clamp(atoi(val.c_str()), 10, 400);
            else if (key == "motion") c.dsuMotion = ParseBool(val);
        }
        else if (section == "updates")
        {
            if (key == "check_at_startup") c.updateCheck = ParseBool(val);
            else if (key == "skip_version") c.updateSkipVersion = val;
        }
        else if (section == "enhancements")
        {
            if (key == "unlock_arcade") c.unlockArcade = ParseBool(val);
            else if (key == "unlock_everything") c.unlockEverything = ParseBool(val);
            else if (key == "travel_story_places") c.travelStoryPlaces = ParseBool(val);
        }
        else if (section == "audio")
        {
            if (key == "master_volume") c.masterVolume = std::clamp(atoi(val.c_str()), 0, 100);
            else if (key == "device") c.audioDevice = val;
            else if (key == "swap_channels") c.audioSwap = ParseBool(val);
        }
        else if (section == "input")
        {
            if (key == "rumble") c.rumble = ParseBool(val);
            else if (key == "mouse_camera_speed") c.mouseCameraSpeed = std::clamp(atoi(val.c_str()), 25, 300);
            else if (key == "mouse_camera_invert_y") c.mouseCameraInvertY = ParseBool(val);
#ifdef __ANDROID__
            else if (key == "touch_controls") c.touchControls = ParseBool(val);
            else if (key == "touch_opacity") c.touchOpacity = std::clamp(atoi(val.c_str()), 10, 100);
            else if (key == "touch_scale") c.touchScale = std::clamp(atoi(val.c_str()), 50, 150);
            else if (key == "touch_tap_a") c.touchTapA = ParseBool(val);
#endif
        }
        else if (section == "gamepad" || section == "keyboard")
        {
            for (int i = 0; i < kControlCount; i++)
                if (key == kControls[i].key) (section == "gamepad" ? c.padBind[i] : c.keyBind[i]) = val;
        }
        else if (section == "paths")
        {
            if (key == "data") c.dataDir = val;
            else if (key == "iso") c.isoPath = val;
        }
    }
}
