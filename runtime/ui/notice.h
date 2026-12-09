#pragma once
#include <string>

// A short message at the top of the screen for a few seconds (e.g. a save that Windows could
// not write). It takes no input and the game keeps running. Any thread. Without the overlay
// (scripted runs) only the caller's log line remains.
void Overlay_Notice(const std::string& title, const std::string& detail);
