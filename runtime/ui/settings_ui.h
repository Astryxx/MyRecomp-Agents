#pragma once

// Settings panel shared by the launcher and the in-game overlay (Dear ImGui). Every
// change is written to config.ini at once. In game, settings that can change live are
// applied immediately; the others ask whether to restart the game.
enum class SettingsHost
{
    Launcher,
    InGame,
};

void SettingsUI_Draw(SettingsHost host);
// In game: the user confirmed "Restart the game?" (the overlay restarts the process).
bool SettingsUI_TakeRestartRequest();
// In game: a choice that should close the overlay was made (a trip from Enhancements > Travel).
bool SettingsUI_TakeCloseRequest();
// A keyboard binding is waiting for its key (that key press is not a hotkey then). Any thread.
bool SettingsUI_CapturingKey();

// The launcher's update notice: Download and install, its progress, Restart and install.
void SettingsUI_DrawUpdateInstall();

// The build version, right-aligned on the current line (the bottom button row).
void SettingsUI_DrawVersion();

// Dark theme with sea-green accents.
void SettingsUI_ApplyStyle();
// Loads a system UI font into the current ImGui context (ImGui's own font if there is none).
// Android: Noto Sans JP from the fonts folder next to the program (the files from the APK).
void SettingsUI_LoadFont();

#ifdef __ANDROID__
#include <string>

struct SDL_Window;
// Pixels per millimetre of the window's screen, for a target targetW pixels wide. Android
// reports 160 dpi as a display scale of 1.
float SettingsUI_PixelsPerMm(SDL_Window* window, float targetW);
// The safe area of the window (away from a camera cut-out and rounded corners), in the pixels of
// a targetW x targetH target: x0, y0, x1, y1.
void SettingsUI_SafeArea(SDL_Window* window, float targetW, float targetH, float out[4]);
// Sets the sizes of the current ImGui style for fingers: text about 2.6 mm high, and buttons and
// other controls about 9 mm high, times F1 > System > Menu size. Returns the font scale for
// style.FontScaleMain. Call it each frame before ImGui::NewFrame. The launcher can use it too.
float SettingsUI_TouchScale(float pxPerMm);
// A finger that drags up or down scrolls the window under it. Call it after the windows of the
// frame are drawn, before ImGui::Render. SettingsUI_Draw calls it; more calls in a frame do nothing.
void SettingsUI_TouchScroll();
// The way a bug report leaves the device (file managers cannot open the folder it is in). Call it
// each frame after the "Make a bug report" button. When a report is ready, it opens Android's
// "save as" dialog one time by itself. Then it shows a "Save a copy..." button (on the same line
// with sameLine) and the state: writing, waiting for the dialog, saving, saved, failed, cancelled.
void SettingsUI_BugReportCopy(bool sameLine);
// "This device": the model, SoC, Android version and GPU driver (android/device_info.h), as
// plain text, so that a screenshot shows them.
void SettingsUI_DrawDeviceSummary();
// Android's file picker for one file of any type (Android filters by MIME type, and most of the
// game's files have none). Waits for the answer and pumps the events. True with the content:// URI
// in out; false when the player cancels. The wait also ends on SDL_EVENT_QUIT or
// SDL_EVENT_TERMINATING (they stay in the queue for the caller), and 10 s after the app is back in
// the foreground without an answer: Android can lose the answer, for example when it makes the
// activity again. Launcher thread only.
bool SettingsUI_PickFile(SDL_Window* window, std::string& out);
#endif
