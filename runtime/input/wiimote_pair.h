#pragma once
// Pairs a Wii Remote with the Bluetooth adapter of the PC. The "Add a device" function of Windows
// asks for a PIN, but the PIN of a Wii Remote is six binary bytes that nobody can type. This
// module finds a remote in sync mode, answers the PIN request and enables the HID service. The
// driver (wiimote_real.cpp) then finds the remote. On other systems, WiimotePair_Supported()
// returns false.
#include <string>

bool WiimotePair_Supported();
// Starts a search (about 30 s) on a worker thread; does nothing while one is running.
void WiimotePair_Start();
bool WiimotePair_Busy();
// Progress or the last result, for the settings; empty before the first search.
std::string WiimotePair_Status();
