#pragma once
// "Make a bug report" (F1 > System and the launcher): writes one zip file to bug_reports/ in the
// data folder. The file contains:
// - the logs of this session and of the previous session
// - config.ini
// - system.txt: the versions of the program, the game and Windows, and the hardware
// - the last sound recording of this session, if there is one
// - the last used save slot, only if the player selects this option
#include <string>

// Starts writing a report on its own thread; false if one is already being written.
bool BugReport_Start(bool includeSaves);
// What the last report did: "" before the first, then a sentence for the menu. `path` gets
// the zip's full path once it is written.
std::string BugReport_Status(std::string* path = nullptr);
bool BugReport_Busy();
