#pragma once
#include <cstdio>
#include <format>
#include <string>

// Android: every line also goes to logcat (tag "MyRecompAgents").
void Log_Write(int level, const std::string& s);
// Moves the log of this session to newPath and continues there (kernel/paths.cpp).
void Log_MoveTo(const char* newPath);
// The file the log goes to; empty when no file is open. Android: the log is in the drop folder
// (Host_DropFolder), not in the data folder.
std::string Log_FilePath();

// Android: true while a run that ended with a fatal error (Fatal) or a crash (a fatal signal) has
// no saved bug report. Such a run leaves the marker file MyRecompAgents.failed next to the log.
// Log_Open finds it at the next start, copies the log of that run to MyRecompAgents.failed.log
// (Log_FailedLogPath) and keeps the state in MyRecompAgents.report-pending, so it lasts over more
// starts until Log_FailedRunReported. Elsewhere: always false.
bool Log_PreviousRunFailed();
// Android: true when this start found the marker of a failed run (not only a pending report of an
// earlier one). Android_KeepPreviousDxvkLogs then copies DXVK's logs of that run. Elsewhere: false.
bool Log_FailedRunFoundAtStart();
// Android: a bug report with the failed run's logs is saved. Clears the pending state; the
// MyRecompAgents.failed.log copies stay until the next failed run. Call it when a bug report save
// reaches SaveCopyState::Done. Elsewhere: does nothing.
void Log_FailedRunReported();
// Android: the copy of the failed run's log (MyRecompAgents.failed.log next to the log), or empty
// when there is none. Elsewhere: empty.
std::string Log_FailedLogPath();
// Android: writes that marker, with detail (one line, may be null) after the first line.
// Async-signal-safe (the crash handler calls it): it opens, writes and closes a path that Log_Open
// prepares. Elsewhere: does nothing.
void Log_MarkRunFailed(const char* detail = nullptr);
// Android: writes text as it is (with its own line breaks) to the log file, for the crash handler.
// Async-signal-safe: no allocation, and it does not wait for the log's lock (a crash inside
// Log_Write holds it). Elsewhere: does nothing.
void Log_WriteSignalSafe(const char* text);

#define LOG_DEBUG(...) Log_Write(0, std::format(__VA_ARGS__))
#define LOG_INFO(...) Log_Write(1, std::format(__VA_ARGS__))
#define LOG_WARN(...) Log_Write(2, std::format(__VA_ARGS__))
#define LOG_ERROR(...) Log_Write(3, std::format(__VA_ARGS__))

// Logs s, shows it in a message box and ends the program. Android: the message box also offers to
// save a bug report (Android's save dialog), and the next start knows that this run failed
// (Log_PreviousRunFailed). The box waits for a message box that is already open
// (Host_ShowMessageBox shows one at a time).
[[noreturn]] void Fatal(const std::string& s);
#define FATAL(...) Fatal(std::format(__VA_ARGS__))
