#pragma once
#include <string>
// Player input: gamepads (any brand, through SDL), keyboard and mouse.
//
// MySims Agents reads only a Wii Remote with a Nunchuk, through KPAD (it has no GameCube
// controller code). Gamepads and the keyboard drive the remote's buttons and the Nunchuk
// stick; the mouse (or the right stick) is the pointer, sent as sensor bar dots
// (wpad_hle.cpp, motion.cpp).
#include <cstdint>

// Logical buttons, named after the Wii controls the game's commands are mapped to
enum : uint32_t
{
    BTN_A = 1u << 0,
    BTN_B = 1u << 1,
    BTN_C = 1u << 2,       // Nunchuk C
    BTN_Z = 1u << 3,       // Nunchuk Z
    BTN_1 = 1u << 4,
    BTN_2 = 1u << 5,
    BTN_PLUS = 1u << 6,
    BTN_MINUS = 1u << 7,
    BTN_HOME = 1u << 8,
    BTN_UP = 1u << 9,
    BTN_DOWN = 1u << 10,
    BTN_LEFT = 1u << 11,
    BTN_RIGHT = 1u << 12,
    BTN_RESET = 1u << 13,  // the console's Reset button (not a Wii Remote button)
    BTN_SCREENSHOT = 1u << 14,   // saves a screenshot (gx/video.cpp); never reaches the game
    BTN_CAMERA_DRAG = 1u << 15,  // held: the mouse turns the camera (input/mouse_camera.cpp); never reaches the game
};

struct PadState
{
    uint32_t buttons;          // BTN_*
    int8_t stickX, stickY;     // movement stick, -128..127 (up is positive)
    int8_t substickX, substickY;
    uint8_t triggerL, triggerR;
    bool connected;
};

// Wii Remote pointer, in KPAD's pos coordinates: (0, 0) is the window center, +-1 its
// edges, y grows downwards. motion.cpp turns it into sensor bar dots.
constexpr float kPointerAway = -1000.0f;   // what the game uses for "pointed away from the screen"
struct PointerState
{
    float x, y;
    bool valid;      // over the game window
};

void Input_Init();
// Called from the WPAD reads; polls devices at most once per host millisecond.
void Input_Poll();
PadState Input_Pad();
PointerState Input_Pointer();
// The Wii Remote's accelerometer (g): a real remote's, else a DSU controller's, when one is
// connected and in use.
bool Input_RemoteAccel(float out[3]);
// A real Wii Remote's Nunchuk accelerometer (g).
bool Input_NunchukAccel(float out[3]);
// The real Wii Remote's latest state (wiimote_real.h), while one is connected and has the
// input (the window is in front and no overlay is open).
struct RealRemoteState;
bool Input_RealRemote(RealRemoteState& out);
void Input_SetRumble(bool on);
// The bindings in g_config changed.
void Input_ReloadBindings();
void Input_StopRumble();

// Scripted input for automated tests: --script <file> (frame-timed events) or --tas <file>
// (runtime/tas, docs/tas.md). While a script runs, real devices are ignored and rumble is off.
void Input_LoadScript(const char* path);
bool Input_ScriptActive();
uint32_t Input_Inject(const std::string& line);   // live control: one script line, "+N" delays it
uint32_t Input_Field();
void Control_Start(int port);                     // input/control.cpp: 127.0.0.1 TCP, one line per command
// Called once per presented frame with a function that saves the frame as a BMP.
void Input_OnPresent(void (*save)(const char* path));
// A script screenshot waits for the next presented frame.
bool Input_ShotPending();
// Each video field (60 per second of game time): scripts step by fields, so a run reaches
// the same screens on a fast or a slow renderer
void Input_OnField();
