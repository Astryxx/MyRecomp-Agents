#pragma once
// Android: chooses the Vulkan driver that DXVK uses (gpu_driver.cpp).
#ifdef __ANDROID__
#include <vulkan/vulkan.h>

#include <string>

// What GpuDriver_Load chose, for the log, the settings and bug reports.
struct GpuDriverInfo
{
    std::string name;      // "Turnip (included)" or "System driver"
    std::string device;    // the GPU name the driver reports
    std::string version;   // the driver's version and Vulkan version
    std::string problem;   // empty, or why DXVK cannot use any driver
};

// Loads the driver once, before the first DXGI factory. choice: "auto", "turnip" or "system".
// "auto" keeps the phone's own driver when it has what DXVK 3.1.1 needs and uses Turnip on
// Adreno GPUs otherwise. sysmem: Turnip renders without its tile memory (TU_DEBUG=sysmem).
// If the start marker of the last start is still there (that start crashed or hung before its
// first picture), it first switches the driver setting as GpuDriver_SwitchForNextStart does, and
// this start uses the new setting (g_config.gpuDriver, g_config.turnipSysmem).
const GpuDriverInfo& GpuDriver_Load(const std::string& choice, bool sysmem);
const GpuDriverInfo& GpuDriver_Info();

// The vkGetInstanceProcAddr of the driver DXVK uses (for Vulkan calls on DXVK's instance, such as
// the driver details in the log). Null before GpuDriver_Load. Not SDL_Vulkan_GetVkGetInstanceProcAddr:
// SDL's loader is the phone's own driver, and its functions do not work on a Turnip instance.
PFN_vkGetInstanceProcAddr GpuDriver_GetInstanceProcAddr();

// The start marker: gpu_start.txt next to config.ini. It names the driver setting in use. A crash
// or a hang in DXVK or the driver does not return a failure, so the next start finds the marker
// and switches the driver (GpuDriver_Load).
// GpuDriver_MarkStarting writes it right before the first D3D11 device of the run (the launcher's
// or the game's). It does nothing after GpuDriver_MarkStarted or when it already wrote the marker.
void GpuDriver_MarkStarting();
// Deletes the marker: call it after the first successful Present (the launcher's or the game's)
// and when a start fails for a reason that is not the GPU driver. Any thread, any number of times.
void GpuDriver_MarkStarted();

// D3D11 did not start with the driver in use: changes the driver setting for the next start and
// saves config.ini. The rules:
// - Turnip failed and the phone's driver is usable: gpu_driver = system.
// - Turnip failed and the phone's driver is not usable: turnip_sysmem = on with the same
//   gpu_driver; if it is already on, there is nothing left to try.
// - The phone's driver failed on an Adreno GPU, and Turnip did not fail to load in this run:
//   gpu_driver = auto when "auto" picks Turnip, else turnip.
// Returns a short text of what the next start uses, in the current language (for example
// "Turnip with system memory rendering"), or "" when there is nothing left to try or config.ini
// cannot be saved. Also deletes the start marker (this failure is handled). Video_DeviceHelp calls
// it right before the program stops.
std::string GpuDriver_SwitchForNextStart();

// A note for the launcher when GpuDriver_Load found the start marker of the last start (in the
// current language), or "" when the last start did not stop before its first picture.
const std::string& GpuDriver_LastStartNote();
#endif
