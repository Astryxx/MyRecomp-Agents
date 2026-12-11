#pragma once
// Android: details of the phone and DXVK's log files, for the log, bug reports and the settings
// (kernel/android_app.cpp).
#ifdef __ANDROID__
#include <filesystem>
#include <string>
#include <vector>

// Several lines, without a line break at the end: the maker and the model, the chip, the Android
// version and API level, the page size, and the GPU driver (GpuDriver_Info: its name, GPU, version
// and problem). Before GpuDriver_Load the GPU driver line says "not loaded yet". English, as in
// bug reports.
std::string Android_DeviceSummary();
// Writes Android_DeviceSummary to the log, one line each.
void Android_LogSystem();

// DXVK's log files in its log folder (DXVK_LOG_PATH, which main.cpp sets to the drop folder): DXVK
// names them after the executable, which is Android's app_process64 (app_process64_d3d11.log,
// app_process64_dxgi.log). The list has the files of this run and their .previous.log copies of
// the last run. Empty when DXVK_LOG_PATH is "none".
std::vector<std::filesystem::path> Android_DxvkLogFiles();
// The <name>.failed.log copies of DXVK's logs of the last failed run (Log_PreviousRunFailed). Later
// starts keep them until the next failed run. Empty when there are none.
std::vector<std::filesystem::path> Android_DxvkFailedLogFiles();
// Renames the DXVK logs of the last run to <name>.previous.log. When that run failed
// (Log_FailedRunFoundAtStart), it first copies them to <name>.failed.log too. DXVK starts its logs
// anew at each start, so this runs before DXVK starts (main.cpp), or the log of a failed run is lost.
void Android_KeepPreviousDxvkLogs();
#endif
