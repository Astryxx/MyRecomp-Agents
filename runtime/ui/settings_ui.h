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
void SettingsUI_LoadFont();
