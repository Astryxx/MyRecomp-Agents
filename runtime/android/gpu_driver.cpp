// Android: chooses the Vulkan driver that DXVK uses.
//
// DXVK 3.1.1 needs Vulkan 1.3 with VK_KHR_maintenance5, VK_KHR_maintenance6, VK_KHR_load_store_op_none,
// VK_EXT_depth_clip_enable and VK_EXT_robustness2 (plus many features). Many phones have older drivers:
// the Qualcomm driver 512.615 of the moto g stylus 5G (2024) reports Vulkan 1.1. On Adreno GPUs the app
// then uses Turnip, the open Vulkan driver for Adreno from Mesa, which the APK includes as
// libvulkan_freedreno.so. Android does not let an app load a second Vulkan driver. So libadrenotools
// loads a second copy of the system's Vulkan loader in its own linker namespace, and that copy loads
// Turnip instead of the phone's driver. The patched DXVK takes the vkGetInstanceProcAddr of that loader
// through dxvk_android_set_vulkan_proc (the DXVK patch that tools/build_android.sh applies).
#ifdef __ANDROID__
#include "gpu_driver.h"
#include "../config.h"
#include "../log.h"
#include "../ui/i18n.h"

#include <adrenotools/driver.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace
{
GpuDriverInfo s_info;
std::string s_lastStartNote;   // GpuDriver_LastStartNote
bool s_loaded = false;
PFN_vkGetInstanceProcAddr s_gipa = nullptr;   // the driver DXVK uses
bool s_usingTurnip = false;
bool s_turnipFailed = false;   // GpuDriver_Load tried Turnip, and it did not load
bool s_adreno = false;         // Turnip can run on this GPU
bool s_systemUsable = false;   // the probe found what DXVK needs in the phone's driver
std::string s_choice;          // gpu_driver of this run (after a switch by the start marker)
bool s_sysmem = false;         // turnip_sysmem of this run

constexpr uint32_t kQualcommVendorId = 0x5143;   // the Qualcomm driver and Turnip
const char* const kRequiredExtensions[] = { "VK_KHR_maintenance5", "VK_KHR_maintenance6", "VK_KHR_load_store_op_none",
                                            "VK_EXT_depth_clip_enable", "VK_EXT_robustness2" };

// What a probe of one driver found: its first GPU, and whether DXVK 3.1.1 can probably use it.
struct Probe
{
    bool ok = false;           // a Vulkan instance and a GPU
    bool usable = false;       // Vulkan 1.3 and the required extensions and features
    uint32_t vendorId = 0;
    VkDriverId driverId = (VkDriverId)0;   // 0: the driver does not tell
    std::string driverName;    // empty: the driver does not tell
    std::string device, version, missing;
    std::string details;       // for the log: the driver's name and build, the device ID
};

void AddMissing(std::string& missing, const std::string& what) { missing += (missing.empty() ? "" : ", ") + what; }

std::string VersionText(uint32_t v) { return std::format("{}.{}.{}", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v)); }

// The driver version as the vendor writes it (Qualcomm: 512.615.98 style; Turnip: the Mesa version).
std::string DriverVersionText(uint32_t vendor, uint32_t v)
{
    if (vendor == kQualcommVendorId) return std::format("{}.{}.{}", v >> 22, (v >> 12) & 0x3FF, v & 0xFFF);
    return std::format("{:#x}", v);
}

// A driver for Vulkan 1.0 refuses apiVersion 1.3 with VK_ERROR_INCOMPATIBLE_DRIVER. A second try with
// 1.0 still tells the GPU and the driver version for the log.
VkResult CreateInstance(PFN_vkCreateInstance create, VkInstance& instance, uint32_t& apiVersion)
{
    VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "MyRecomp - Agents";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ci{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ci.pApplicationInfo = &app;
    VkResult vr = create(&ci, nullptr, &instance);
    if (vr == VK_ERROR_INCOMPATIBLE_DRIVER)
    {
        app.apiVersion = VK_API_VERSION_1_0;
        vr = create(&ci, nullptr, &instance);
    }
    apiVersion = app.apiVersion;
    return vr;
}

Probe ProbeDriver(PFN_vkGetInstanceProcAddr gipa)
{
    Probe p;
    auto createInstance = (PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance");
    if (!createInstance) { p.missing = "no vkCreateInstance"; return p; }
    VkInstance instance = VK_NULL_HANDLE;
    uint32_t instanceVersion = 0;
    VkResult vr = CreateInstance(createInstance, instance, instanceVersion);
    if (vr != VK_SUCCESS) { p.missing = std::format("vkCreateInstance failed ({})", (int)vr); return p; }
    auto destroyInstance = (PFN_vkDestroyInstance)gipa(instance, "vkDestroyInstance");
    auto enumDevices = (PFN_vkEnumeratePhysicalDevices)gipa(instance, "vkEnumeratePhysicalDevices");
    auto getProps = (PFN_vkGetPhysicalDeviceProperties)gipa(instance, "vkGetPhysicalDeviceProperties");
    // a Vulkan 1.1 function: only on a 1.1 instance (the try with 1.0 gives a 1.0 instance)
    auto getProps2 = instanceVersion >= VK_API_VERSION_1_1
                         ? (PFN_vkGetPhysicalDeviceProperties2)gipa(instance, "vkGetPhysicalDeviceProperties2")
                         : nullptr;
    auto enumExts = (PFN_vkEnumerateDeviceExtensionProperties)gipa(instance, "vkEnumerateDeviceExtensionProperties");
    uint32_t count = 0;
    if (enumDevices && getProps && enumExts && enumDevices(instance, &count, nullptr) == VK_SUCCESS && count > 0)
    {
        std::vector<VkPhysicalDevice> devices(count);
        enumDevices(instance, &count, devices.data());
        VkPhysicalDeviceProperties props{};
        getProps(devices[0], &props);
        uint32_t extCount = 0;
        enumExts(devices[0], nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> exts(extCount);
        enumExts(devices[0], nullptr, &extCount, exts.data());
        exts.resize(extCount);
        auto hasExt = [&](const char* name) {
            for (const VkExtensionProperties& e : exts)
                if (strcmp(e.extensionName, name) == 0) return true;
            return false;
        };
        p.ok = true;
        p.vendorId = props.vendorID;
        p.device = props.deviceName;
        p.version = std::format("driver {}, Vulkan {}", DriverVersionText(props.vendorID, props.driverVersion), VersionText(props.apiVersion));
        p.details = std::format("device id {:#010x}", props.deviceID);
        // the driver's name tells Turnip from the Qualcomm driver (both report Qualcomm's vendor ID)
        if (getProps2 && props.apiVersion >= VK_API_VERSION_1_1 &&
            (props.apiVersion >= VK_API_VERSION_1_2 || hasExt("VK_KHR_driver_properties")))
        {
            VkPhysicalDeviceDriverProperties driver{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
            VkPhysicalDeviceProperties2 props2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
            props2.pNext = &driver;
            getProps2(devices[0], &props2);
            p.driverId = driver.driverID;
            p.driverName = driver.driverName;
            if (driver.driverName[0])
                p.details = std::format("{}, {}, {}", (const char*)driver.driverName, (const char*)driver.driverInfo, p.details);
        }
        if (props.apiVersion < VK_API_VERSION_1_3) AddMissing(p.missing, "Vulkan 1.3");
        // the Vulkan 1.0 features that DXVK requires (dxvk_device_info.cpp), and its push data size
        auto getFeatures = (PFN_vkGetPhysicalDeviceFeatures)gipa(instance, "vkGetPhysicalDeviceFeatures");
        if (getFeatures)
        {
            VkPhysicalDeviceFeatures f{};
            getFeatures(devices[0], &f);
            const struct { VkBool32 have; const char* name; } features[] = {
                { f.depthBiasClamp, "depthBiasClamp" }, { f.depthClamp, "depthClamp" }, { f.dualSrcBlend, "dualSrcBlend" },
                { f.fillModeNonSolid, "fillModeNonSolid" }, { f.fragmentStoresAndAtomics, "fragmentStoresAndAtomics" },
                { f.fullDrawIndexUint32, "fullDrawIndexUint32" }, { f.geometryShader, "geometryShader" },
                { f.imageCubeArray, "imageCubeArray" }, { f.independentBlend, "independentBlend" },
                { f.multiDrawIndirect, "multiDrawIndirect" }, { f.multiViewport, "multiViewport" },
                { f.occlusionQueryPrecise, "occlusionQueryPrecise" }, { f.robustBufferAccess, "robustBufferAccess" },
                { f.sampleRateShading, "sampleRateShading" }, { f.samplerAnisotropy, "samplerAnisotropy" },
                { f.shaderClipDistance, "shaderClipDistance" }, { f.shaderCullDistance, "shaderCullDistance" },
                { f.shaderImageGatherExtended, "shaderImageGatherExtended" }, { f.shaderInt16, "shaderInt16" },
                { f.shaderInt64, "shaderInt64" }, { f.shaderSampledImageArrayDynamicIndexing, "shaderSampledImageArrayDynamicIndexing" },
                { f.textureCompressionBC, "textureCompressionBC" },
            };
            for (const auto& feature : features)
                if (!feature.have) AddMissing(p.missing, feature.name);
        }
        if (props.limits.maxPushConstantsSize < 256)
            AddMissing(p.missing, std::format("256 bytes of push constants (has {})", props.limits.maxPushConstantsSize));
        for (const char* need : kRequiredExtensions)
            if (!hasExt(need)) AddMissing(p.missing, need);
        p.usable = p.missing.empty();
    }
    else
        p.missing = "no GPU";
    if (destroyInstance) destroyInstance(instance, nullptr);
    return p;
}

// The folder of libmain.so, with a '/' at the end. With useLegacyPackaging (android/app/build.gradle)
// Android extracts the APK's libraries there, and libadrenotools needs its hook libraries and the
// driver in that folder.
std::string LibraryFolder()
{
    Dl_info info{};
    if (!dladdr((void*)&LibraryFolder, &info) || !info.dli_fname) return {};
    std::string path = info.dli_fname;
    size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

bool Exists(const std::string& path)
{
    struct stat st{};
    return stat(path.c_str(), &st) == 0;
}

std::string Property(const char* name)
{
    char v[PROP_VALUE_MAX] = {};
    __system_property_get(name, v);
    return v;
}

// An Adreno GPU, for when the probe of the phone's driver failed: Qualcomm phones name their Vulkan
// driver "adreno" (vulkan.adreno.so) and their chip maker "QTI".
bool AdrenoByProperty() { return Property("ro.hardware.vulkan") == "adreno" || Property("ro.soc.manufacturer") == "QTI"; }

// The setter of the DXVK patch in lib, or null.
using SetVulkanProc = void (*)(PFN_vkGetInstanceProcAddr);
SetVulkanProc FindSetter(const char* lib)
{
    void* h = dlopen(lib, RTLD_NOW | RTLD_NOLOAD);
    if (!h) h = dlopen(lib, RTLD_NOW);
    return h ? (SetVulkanProc)dlsym(h, "dxvk_android_set_vulkan_proc") : nullptr;
}

// Gives DXVK the driver. The DXGI library makes DXVK's Vulkan instance, so its setter must work. The
// D3D11 library has its own copy of the loader code; it gets the driver too, but only after DXGI, so
// the two never disagree.
bool HandToDxvk(PFN_vkGetInstanceProcAddr gipa)
{
    SetVulkanProc dxgi = FindSetter("libdxvk_dxgi.so");
    if (!dxgi)
    {
        LOG_ERROR("GPU driver: libdxvk_dxgi.so has no dxvk_android_set_vulkan_proc (DXVK built without the Android patch?)");
        return false;
    }
    dxgi(gipa);
    if (SetVulkanProc d3d11 = FindSetter("libdxvk_d3d11.so")) d3d11(gipa);
    else LOG_WARN("GPU driver: libdxvk_d3d11.so has no dxvk_android_set_vulkan_proc");
    return true;
}

PFN_vkGetInstanceProcAddr LoadTurnip(bool sysmem, std::string& error)
{
    const std::string dir = LibraryFolder();
    if (dir.empty()) { error = "cannot find the app's library folder"; return nullptr; }
    // libadrenotools returns null without a reason when a file is missing
    for (const char* file : { "libvulkan_freedreno.so", "libhook_impl.so", "libmain_hook.so" })
        if (!Exists(dir + file))
        {
            error = std::format("{}{} is missing (an APK without Turnip, or without useLegacyPackaging)", dir, file);
            return nullptr;
        }
    // set before the driver loads: Turnip reads TU_DEBUG once
    if (sysmem) setenv("TU_DEBUG", "sysmem", 0);
    dlerror();   // clears an old error
    void* h = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, dir.c_str(), dir.c_str(),
                                         "libvulkan_freedreno.so", nullptr, nullptr);
    if (!h)
    {
        const char* e = dlerror();
        error = std::format("libadrenotools could not load {}libvulkan_freedreno.so ({})", dir, e ? e : "no details");
        return nullptr;
    }
    // never closed: DXVK keeps using the driver until the app exits
    auto gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
    if (!gipa) error = "the Vulkan loader of libadrenotools has no vkGetInstanceProcAddr";
    return gipa;
}

// Turnip reports VK_DRIVER_ID_MESA_TURNIP and the driver name "turnip Mesa driver".
bool IsTurnip(const Probe& p)
{
    std::string name = p.driverName;
    for (char& c : name) c = (char)tolower((unsigned char)c);
    return p.driverId == VK_DRIVER_ID_MESA_TURNIP || name.find("turnip") != std::string::npos;
}

// ---- What the next start tries after a failed start ----

// What a start tried: the driver settings, the driver it used and what the probes found.
struct StartState
{
    std::string choice = "auto";
    bool sysmem = false;
    bool usingTurnip = false;
    bool turnipFailed = false;
    bool systemUsable = false;
    bool adreno = false;
};

StartState CurrentState() { return { s_choice, s_sysmem, s_usingTurnip, s_turnipFailed, s_systemUsable, s_adreno }; }

enum class Next { None, System, Turnip };

// The rules of GpuDriver_SwitchForNextStart (gpu_driver.h): the settings for the next start after
// the start s failed.
Next Decide(const StartState& s, std::string& choice, bool& sysmem)
{
    choice = s.choice;
    sysmem = s.sysmem;
    if (s.usingTurnip)
    {
        if (s.systemUsable)
        {
            choice = "system";
            return Next::System;
        }
        if (s.sysmem) return Next::None;
        sysmem = true;
        return Next::Turnip;
    }
    if (!s.adreno || s.turnipFailed) return Next::None;
    // "auto" picks Turnip on Adreno when the phone's driver is not usable (GpuDriver_Load)
    choice = s.systemUsable ? "turnip" : "auto";
    return Next::Turnip;
}

std::string NextText(Next next, bool sysmem)
{
    if (next == Next::System) return "the phone's driver";
    return sysmem ? "Turnip with system memory rendering" : "Turnip";
}

// The same in the current language, for the message
std::string NextTextTranslated(Next next, bool sysmem)
{
    if (next == Next::System) return TR("Phone's driver");
    return sysmem ? TR("Turnip with system memory rendering") : TR("Turnip (included)");
}

// ---- The start marker (gpu_driver.h) ----

std::mutex s_markerMutex;
std::atomic<bool> s_markerDone{ false };   // GpuDriver_MarkStarted, or the failure is handled
bool s_markerWritten = false;              // GpuDriver_MarkStarting wrote it

std::filesystem::path MarkerPath()
{
    const std::string& config = Config_Path();
    return config.empty() ? std::filesystem::path() : std::filesystem::path(config).parent_path() / "gpu_start.txt";
}

// stage: "turnip" (GpuDriver_Load loads and probes Turnip) or "d3d11" (the first D3D11 device)
void WriteMarker(const char* stage)
{
    const std::filesystem::path path = MarkerPath();
    if (path.empty()) return;
    const StartState s = CurrentState();
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << "# The GPU driver is starting. The app deletes this file after its first picture. If the file is\n"
         "# still here at the next start, the last start crashed or hung, and the app switches the GPU driver.\n"
      << std::format("stage = {}\ngpu_driver = {}\nturnip_sysmem = {}\nturnip = {}\nturnip_failed = {}\nsystem_usable = {}\nadreno = {}\n",
                     stage, s.choice, s.sysmem, s.usingTurnip, s.turnipFailed, s.systemUsable, s.adreno);
    f.flush();
    if (!f) LOG_WARN("GPU driver: cannot write the start marker {}", path.string());
}

void DeleteMarker()
{
    const std::filesystem::path path = MarkerPath();
    std::error_code ec;
    if (!path.empty()) std::filesystem::remove(path, ec);
}

bool ReadMarker(const std::filesystem::path& path, StartState& s, std::string& stage)
{
    std::ifstream f(path);
    if (!f) return false;
    int found = 0;
    std::string line;
    while (std::getline(f, line))
    {
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find(" = ");
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 3);
        const bool on = value == "true";
        found++;
        if (key == "stage") stage = value;
        else if (key == "gpu_driver") s.choice = value;
        else if (key == "turnip_sysmem") s.sysmem = on;
        else if (key == "turnip") s.usingTurnip = on;
        else if (key == "turnip_failed") s.turnipFailed = on;
        else if (key == "system_usable") s.systemUsable = on;
        else if (key == "adreno") s.adreno = on;
        else found--;
    }
    return found == 7;
}

// GpuDriver_Load, before anything else: the marker of the last start is still there, so that start
// crashed or hung before its first picture. The same switch as for a returned failure, for this
// start. choice and sysmem: the settings, changed by the switch.
void CheckLastStart(std::string& choice, bool& sysmem)
{
    const std::filesystem::path path = MarkerPath();
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) return;
    StartState last;
    std::string stage;
    const bool read = ReadMarker(path, last, stage);
    DeleteMarker();
    if (!read)
    {
        LOG_WARN("GPU driver: the start marker {} cannot be read; the driver setting stays", path.string());
        return;
    }
    LOG_WARN("GPU driver: the last start stopped before its first picture (a crash or a hang while {} with {}; "
             "gpu_driver = {}, turnip_sysmem = {})",
             stage == "turnip" ? "loading Turnip" : "starting D3D11", last.usingTurnip ? "Turnip" : "the system driver",
             last.choice, last.sysmem);
    if (last.choice != choice || last.sysmem != sysmem)
    {
        LOG_INFO("GPU driver: the settings changed since then (gpu_driver = {}, turnip_sysmem = {}); they stay", choice, sysmem);
        return;
    }
    std::string nextChoice;
    bool nextSysmem = false;
    const Next next = Decide(last, nextChoice, nextSysmem);
    if (next == Next::None)
    {
        LOG_WARN("GPU driver: there is no other driver setting to try; this start uses the same one");
        s_lastStartNote = TR("The last start stopped before its first picture. There is no other GPU driver setting to try.");
        return;
    }
    g_config.gpuDriver = nextChoice;
    g_config.turnipSysmem = nextSysmem;
    if (!Config_Save()) LOG_ERROR("GPU driver: cannot save the new driver setting; only this start uses it");
    LOG_WARN("GPU driver: this start uses {} (gpu_driver = {}, turnip_sysmem = {})", NextText(next, nextSysmem), nextChoice, nextSysmem);
    choice = nextChoice;
    sysmem = nextSysmem;
    s_lastStartNote = TRF("The last start stopped before its first picture. This start uses {0}.",
                          { NextTextTranslated(next, nextSysmem) });
}
}   // namespace

const GpuDriverInfo& GpuDriver_Info() { return s_info; }
const std::string& GpuDriver_LastStartNote() { return s_lastStartNote; }
PFN_vkGetInstanceProcAddr GpuDriver_GetInstanceProcAddr() { return s_gipa; }

void GpuDriver_MarkStarting()
{
    std::lock_guard lk(s_markerMutex);
    if (!s_loaded || s_markerDone || s_markerWritten) return;
    s_markerWritten = true;
    WriteMarker("d3d11");
}

void GpuDriver_MarkStarted()
{
    if (s_markerDone) return;
    std::lock_guard lk(s_markerMutex);
    if (s_markerDone.exchange(true)) return;
    DeleteMarker();
    if (s_markerWritten) LOG_INFO("GPU driver: the first picture is on the screen; start marker deleted");
}

std::string GpuDriver_SwitchForNextStart()
{
    if (!s_loaded) return {};
    {
        // the failure is handled here: the next start needs no marker
        std::lock_guard lk(s_markerMutex);
        s_markerDone = true;
        DeleteMarker();
    }
    const std::string failed = s_info.name + (s_usingTurnip && s_sysmem ? " (system memory rendering)" : "");
    std::string choice;
    bool sysmem = false;
    const Next next = Decide(CurrentState(), choice, sysmem);
    if (next == Next::None)
    {
        LOG_WARN("GPU driver: D3D11 did not start with {}, and there is no other driver setting to try", failed);
        return {};
    }
    g_config.gpuDriver = choice;
    g_config.turnipSysmem = sysmem;
    if (!Config_Save())
    {
        LOG_ERROR("GPU driver: D3D11 did not start with {}; cannot save gpu_driver = {}, turnip_sysmem = {} for the next start",
                  failed, choice, sysmem);
        return {};
    }
    LOG_WARN("GPU driver: D3D11 did not start with {}; the next start uses {} (gpu_driver = {}, turnip_sysmem = {})", failed,
             NextText(next, sysmem), choice, sysmem);
    return NextTextTranslated(next, sysmem);
}

const GpuDriverInfo& GpuDriver_Load(const std::string& configChoice, bool configSysmem)
{
    if (s_loaded) return s_info;
    s_loaded = true;
    std::string choice = configChoice;
    bool sysmem = configSysmem;
    CheckLastStart(choice, sysmem);
    s_choice = choice;
    s_sysmem = sysmem;

    // the phone's own driver first: its probe tells whether Turnip is needed
    Probe system;
    void* vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    auto systemGipa = vk ? (PFN_vkGetInstanceProcAddr)dlsym(vk, "vkGetInstanceProcAddr") : nullptr;
    if (systemGipa) system = ProbeDriver(systemGipa);
    else system.missing = "no libvulkan.so";
    if (system.ok)
        LOG_INFO("GPU driver: system driver: {} ({}; {}){}", system.device, system.version, system.details,
                 system.usable ? "" : "; missing for DXVK: " + system.missing);
    else
        LOG_WARN("GPU driver: the system driver does not work ({})", system.missing);

    s_systemUsable = system.usable;
    const bool adreno = s_adreno = system.ok ? system.vendorId == kQualcommVendorId : AdrenoByProperty();
    const bool wantTurnip = choice == "turnip" || (choice != "system" && !system.usable && adreno);
    LOG_INFO("GPU driver: setting {}{}, {}", choice, sysmem ? " with turnip_sysmem" : "",
             wantTurnip ? "trying Turnip" : "using the system driver");
    std::string turnipError;
    if (wantTurnip)
    {
        // Loading and probing Turnip can crash: the marker lets the next start switch the driver.
        // GpuDriver_MarkStarting writes it again for the first D3D11 device.
        s_usingTurnip = true;
        WriteMarker("turnip");
        PFN_vkGetInstanceProcAddr gipa = LoadTurnip(sysmem, turnipError);
        Probe turnip;
        if (gipa) turnip = ProbeDriver(gipa);
        DeleteMarker();
        s_usingTurnip = false;
        if (gipa && turnip.ok && !IsTurnip(turnip))
            // the hook of libadrenotools failed, and the loader took another driver (the phone's)
            turnipError = std::format("libadrenotools loaded {} driver, not Turnip ({})",
                                      turnip.driverId != 0 ? "another" : "an unknown", turnip.details);
        else if (gipa && turnip.ok)
        {
            LOG_INFO("GPU driver: Turnip: {} ({}; {}){}{}", turnip.device, turnip.version, turnip.details, sysmem ? "; sysmem" : "",
                     turnip.usable ? "" : "; missing for DXVK: " + turnip.missing);
            if (HandToDxvk(gipa))
            {
                s_gipa = gipa;
                s_usingTurnip = true;
                s_info = { "Turnip (included)", turnip.device, turnip.version, turnip.usable ? "" : "Turnip lacks " + turnip.missing };
                return s_info;
            }
            turnipError = "DXVK cannot take the Turnip driver";
        }
        else if (gipa)
            turnipError = "Turnip does not work (" + turnip.missing + ")";
        LOG_ERROR("GPU driver: Turnip is not usable: {}; using the system driver", turnipError);
        s_turnipFailed = true;
    }
    // DXVK opens libvulkan.so itself, the same loader as systemGipa
    s_gipa = systemGipa;
    std::string problem;
    if (!system.usable)
    {
        problem = system.ok ? "This phone's GPU driver lacks " + system.missing : "This phone's GPU driver does not work (" + system.missing + ")";
        if (!turnipError.empty()) problem = "Turnip did not start: " + turnipError + ". " + problem;
        LOG_ERROR("GPU driver: {}: DXVK will probably not start", problem);
    }
    s_info = { "System driver", system.device, system.version, problem };
    return s_info;
}
#endif
