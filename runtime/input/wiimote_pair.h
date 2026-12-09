#pragma once
// Pairs a real Wii Remote with the PC's Bluetooth adapter, as Dolphin does on Windows.
// Windows' own "Add a device" asks for a PIN that cannot be typed: a Wii Remote's PIN is the
// six raw bytes of an address. This module searches for a remote in sync mode, answers the PIN
// request itself, and turns on the remote's HID service, so Windows connects it and the driver
// (wiimote_real.cpp) finds it. Windows only; elsewhere WiimotePair_Supported() is false.
#include <string>

bool WiimotePair_Supported();
// Starts a search (about 30 s) on a worker thread; does nothing while one is running.
void WiimotePair_Start();
bool WiimotePair_Busy();
// Progress or the last result, for the settings; empty before the first search.
std::string WiimotePair_Status();
