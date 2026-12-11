// Android only: start-up work that the other systems do not need.
// - The files that ship in the APK (fonts, licenses, ...) go to <data folder>/app, the folder
//   that Host_ExePath() names, so code that looks next to the exe finds them. The source code
//   archives under licenses/ stay in the APK.
// - The details of the phone (android/device_info.h), for the log, bug reports and the settings.
// - DXVK's log files, which the bug report takes and the start keeps as .previous.log copies, and
//   as .failed.log copies after a failed run.
#ifdef __ANDROID__
#include "host.h"
#include "../log.h"
#include "../android/device_info.h"
#include "../android/gpu_driver.h"

#include <SDL3/SDL.h>
#include <android/api-level.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
// A path from the manifest that stays inside the app folder ('/' separators, no "..")
bool SafeRelative(const std::string& rel)
{
    if (rel.empty() || rel[0] == '/' || rel.find('\\') != std::string::npos) return false;
    for (const auto& part : fs::path(rel))
        if (part == "..") return false;
    return true;
}

// Copies one APK asset to dest; false with SDL's error on failure. A relative name opens the APK
// asset, but SDL first tries the same name in the data folder (no shipped name is used there). The
// copy goes to <dest>.part first and replaces dest only when it is complete: a cut-off font would
// crash stb_truetype.
bool CopyAsset(const std::string& rel, const fs::path& dest, uint64_t& bytes, std::string& error)
{
    SDL_IOStream* in = SDL_IOFromFile(rel.c_str(), "rb");
    if (!in)
    {
        error = SDL_GetError();
        return false;
    }
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    fs::path part = dest;
    part += ".part";
    FILE* out = fopen(part.c_str(), "wb");
    if (!out)
    {
        error = "cannot write " + part.string();
        SDL_CloseIO(in);
        return false;
    }
    const uint64_t before = bytes;
    std::vector<char> buf(1 << 20);
    bool ok = true;
    for (;;)
    {
        size_t n = SDL_ReadIO(in, buf.data(), buf.size());
        if (n == 0)
        {
            if (SDL_GetIOStatus(in) != SDL_IO_STATUS_EOF)
            {
                error = SDL_GetError();
                ok = false;
            }
            break;
        }
        if (fwrite(buf.data(), 1, n, out) != n)
        {
            error = "cannot write " + dest.string() + " (is the phone full?)";
            ok = false;
            break;
        }
        bytes += n;
    }
    SDL_CloseIO(in);
    if (fclose(out) != 0 && ok)
    {
        error = "cannot write " + dest.string();
        ok = false;
    }
    if (ok)
    {
        fs::rename(part, dest, ec);   // replaces the old file
        if (ec)
        {
            error = "cannot rename " + part.string() + " (" + ec.message() + ")";
            ok = false;
        }
    }
    if (!ok)
    {
        fs::remove(part, ec);
        bytes = before;
    }
    return ok;
}

// The lines of a manifest, without '\r' and without the empty lines at the end
std::vector<std::string> Lines(const std::string& text)
{
    std::vector<std::string> lines;
    for (size_t pos = 0; pos < text.size();)
    {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        pos = end + 1;
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}

// A source code archive under licenses/, such as licenses/vkd3d/vkd3d-2.1.tar.xz (the source of an
// LGPL library). The APK holds it for those who want it. Nothing reads it from the app folder, so
// it is not copied there.
bool SourceArchive(const std::string& rel)
{
    if (rel.rfind("licenses/", 0) != 0) return false;
    for (const char* ext : { ".tar", ".tar.xz", ".tar.gz", ".tgz", ".tar.bz2", ".tar.zst", ".zip" })
        if (rel.ends_with(ext)) return true;
    return false;
}

std::string Property(const char* name)
{
    char v[PROP_VALUE_MAX] = {};
    __system_property_get(name, v);
    return v[0] ? v : "?";
}
}   // namespace

// assets/manifest.txt: "version <version> files-sha256:<hash of the files>", then one path per
// line. When any line differs from <app folder>/manifest.txt (a new version, or a build of the same
// version with other files or other contents: tools/build_android.sh writes the hash), the
// files are copied again, and the files that only the old manifest names are deleted. The manifest
// goes last, so an interrupted copy runs again at the next start.
void Android_InstallAssets()
{
    const fs::path appDir = Host_ExePath().parent_path();
    size_t size = 0;
    char* data = (char*)SDL_LoadFile("manifest.txt", &size);
    if (!data)
    {
        LOG_WARN("APK files: no manifest.txt in the APK ({})", SDL_GetError());
        return;
    }
    const std::string manifest(data, size);
    SDL_free(data);
    const std::vector<std::string> lines = Lines(manifest);
    const std::string version = lines.empty() ? std::string() : lines[0];
    std::vector<std::string> oldLines;
    {
        std::ifstream f(appDir / "manifest.txt", std::ios::binary);
        if (f.is_open())
        {
            oldLines = Lines(std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()));
            if (oldLines == lines)
            {
                LOG_INFO("APK files: up to date ({})", version);
                return;
            }
        }
    }
    int files = 0, failed = 0, archives = 0;
    uint64_t bytes = 0;
    std::set<std::string> copied;   // the paths that the app folder keeps
    for (size_t i = 1; i < lines.size(); i++)
    {
        const std::string& rel = lines[i];
        if (rel.empty()) continue;
        if (!SafeRelative(rel))
        {
            LOG_WARN("APK files: skipped the path {}", rel);
            continue;
        }
        if (SourceArchive(rel))
        {
            archives++;
            continue;
        }
        copied.insert(rel);
        std::string error;
        if (CopyAsset(rel, appDir / rel, bytes, error)) files++;
        else
        {
            LOG_WARN("APK files: cannot copy {} ({})", rel, error);
            failed++;
        }
    }
    // the files of an older build that this build does not copy (an earlier build copied the
    // source archives too)
    int removed = 0;
    for (size_t i = 1; i < oldLines.size(); i++)
    {
        const std::string& rel = oldLines[i];
        std::error_code ec;
        if (rel.empty() || !SafeRelative(rel) || copied.count(rel)) continue;
        if (fs::remove(appDir / rel, ec)) removed++;
    }
    if (failed)
    {
        LOG_WARN("APK files: {} of {} files not copied; the next start tries again", failed, files + failed);
        return;
    }
    std::ofstream out(appDir / "manifest.txt", std::ios::binary | std::ios::trunc);
    out << manifest;
    if (!out.flush()) LOG_WARN("APK files: cannot write {}", (appDir / "manifest.txt").string());
    LOG_INFO("APK files: copied {} files ({:.1f} MB) for {}; {} source archives stay in the APK; {} old files deleted", files,
             bytes / 1048576.0, version, archives, removed);
}

std::string Android_DeviceSummary()
{
    std::string s = std::format("Phone: {} {}\n", Property("ro.product.manufacturer"), Property("ro.product.model"));
    // ro.soc.* comes with Android 12; older systems name the chip in ro.board.platform
    const std::string socMaker = Property("ro.soc.manufacturer"), socModel = Property("ro.soc.model");
    if (socModel != "?") s += std::format("Chip: {} {}\n", socMaker, socModel);
    else s += std::format("Chip: {} (board platform)\n", Property("ro.board.platform"));
    s += std::format("Android: {} (API {})\n", Property("ro.build.version.release"), android_get_device_api_level());
    s += std::format("Page size: {} KB\n", sysconf(_SC_PAGESIZE) / 1024);
    const GpuDriverInfo& gpu = GpuDriver_Info();
    if (gpu.name.empty()) s += "GPU driver: not loaded yet";
    else
    {
        s += "GPU driver: " + gpu.name;
        for (const std::string* part : { &gpu.device, &gpu.version })
            if (!part->empty()) s += ", " + *part;
        if (!gpu.problem.empty()) s += "\nGPU driver problem: " + gpu.problem;
    }
    return s;
}

void Android_LogSystem()
{
    for (const std::string& line : Lines(Android_DeviceSummary())) LOG_INFO("device: {}", line);
}

namespace
{
// DXVK's log folder (dxvk/src/util/log/log.cpp: DXVK_LOG_PATH, "none" for no files)
fs::path DxvkLogFolder()
{
    const char* p = getenv("DXVK_LOG_PATH");
    if (!p || !*p || strcmp(p, "none") == 0) return {};
    return fs::path(p);
}

// DXVK's log names start with the executable's name and '_' (util_env.cpp reads /proc/self/exe)
std::string DxvkLogPrefix()
{
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    return (ec || exe.empty() ? std::string("app_process64") : exe.filename().string()) + "_";
}

bool IsPrevious(const std::string& name) { return name.ends_with(".previous.log"); }
bool IsFailed(const std::string& name) { return name.ends_with(".failed.log"); }

enum class DxvkKind { Current, Previous, Failed };

// DXVK's logs of one kind, sorted
std::vector<fs::path> DxvkLogs(DxvkKind kind)
{
    std::vector<fs::path> files;
    const fs::path dir = DxvkLogFolder();
    if (dir.empty()) return files;
    const std::string prefix = DxvkLogPrefix();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
    {
        const std::string name = e.path().filename().string();
        if (!e.is_regular_file(ec) || !name.starts_with(prefix) || !name.ends_with(".log")) continue;
        const DxvkKind k = IsPrevious(name) ? DxvkKind::Previous : IsFailed(name) ? DxvkKind::Failed : DxvkKind::Current;
        if (k == kind) files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    return files;
}
}   // namespace

std::vector<fs::path> Android_DxvkLogFiles()
{
    std::vector<fs::path> files = DxvkLogs(DxvkKind::Current);
    for (const fs::path& p : DxvkLogs(DxvkKind::Previous)) files.push_back(p);
    return files;
}

std::vector<fs::path> Android_DxvkFailedLogFiles() { return DxvkLogs(DxvkKind::Failed); }

void Android_KeepPreviousDxvkLogs()
{
    // The last run failed (Log_FailedRunFoundAtStart): its logs also become .failed.log copies,
    // which later starts keep, and the copies of an older failed run go.
    const bool failed = Log_FailedRunFoundAtStart();
    if (failed)
        for (const fs::path& old : DxvkLogs(DxvkKind::Failed))
        {
            std::error_code ec;
            fs::remove(old, ec);
        }
    int kept = 0, keptFailed = 0;
    for (const fs::path& log : DxvkLogs(DxvkKind::Current))
    {
        std::error_code ec;
        if (failed)
        {
            fs::path copy = log;
            copy.replace_extension(".failed.log");
            if (fs::copy_file(log, copy, fs::copy_options::overwrite_existing, ec)) keptFailed++;
            else LOG_WARN("DXVK logs: cannot copy {} ({})", log.string(), ec.message());
        }
        fs::path previous = log;
        previous.replace_extension(".previous.log");   // replaces the copy of the run before
        fs::rename(log, previous, ec);
        if (ec) LOG_WARN("DXVK logs: cannot rename {} ({})", log.string(), ec.message());
        else kept++;
    }
    if (kept) LOG_INFO("DXVK logs: kept {} logs of the last run as .previous.log", kept);
    if (keptFailed) LOG_INFO("DXVK logs: kept {} logs of the failed run as .failed.log", keptFailed);
}
#endif
