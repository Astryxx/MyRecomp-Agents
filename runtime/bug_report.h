#pragma once
// "Make a bug report" (F1 > System, also in the launcher): one zip for a tester to send, in
// bug_reports/ next to the exe. It holds the log and the previous run's log, config.ini, a
// system.txt (version, game release, Windows, processor, memory, graphics card), this run's
// last sound capture if there is one, and the save slot played last only when the player
// asks for it.
#include <string>

// Starts writing a report on its own thread; false if one is already being written.
bool BugReport_Start(bool includeSaves);
// What the last report did: "" before the first, then a sentence for the menu. `path` gets
// the zip's full path once it is written.
std::string BugReport_Status(std::string* path = nullptr);
bool BugReport_Busy();
