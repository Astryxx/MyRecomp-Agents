#pragma once
// "Make a bug report" (F1 > System and the launcher): writes one zip file to bug_reports/ in the
// data folder. Android: bug_reports/ in the drop folder (Host_DropFolder), next to the logs. File
// managers cannot open that folder on Android 13 and later, so the player saves a copy
// (Host_SaveCopyAs). The file contains:
// - the logs of this session and of the previous session
// - config.ini
// - system.txt: the versions of the program, the game and the system, and the hardware (Android:
//   the phone, the chip and the GPU driver, android/device_info.h)
// - Android: DXVK's logs (dxvk/) of this session and of the previous session
// - Android: the logs of the last run that ended with a fatal error or a crash (failed_run/:
//   MyRecompAgents.failed.log and dxvk/), when there was one (Log_FailedLogPath). system.txt says
//   when that run ended and whether its report was still pending. The caller calls
//   Log_FailedRunReported when the player has saved a copy (SaveCopyState::Done).
// - the last sound recording of this session, if there is one
// - the last used save slot, only if the player selects this option
#include <filesystem>
#include <string>

// Starts writing a report on its own thread; false if one is already being written.
bool BugReport_Start(bool includeSaves);
// Writes a report and returns when it is written (the same report as BugReport_Start, and the
// same status). out: the zip's full path. error: a sentence on why it failed. Waits up to 10 s
// for a report that BugReport_Start is writing.
bool BugReport_WriteNow(bool includeSaves, std::filesystem::path& out, std::string& error);
// What the last report did: "" before the first, then a sentence for the menu. `path` gets
// the zip's full path once it is written.
std::string BugReport_Status(std::string* path = nullptr);
bool BugReport_Busy();
