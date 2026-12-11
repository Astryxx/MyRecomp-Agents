// "Make a bug report" (see bug_report.h). The zip is written without compression (logs and
// saves are small), with SDL's CRC-32, so no zip library is needed.
#include "kernel/paths.h"
#include "bug_report.h"
#include "audio/audio_out.h"
#include "config.h"
#include "gx/video.h"
#include "kernel/host.h"
#include "log.h"
#include "region.h"
#include "save_transfer.h"
#include "version.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/utsname.h>
#endif
#ifdef __ANDROID__
#include "android/device_info.h"
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace
{
std::atomic<bool> s_busy{ false };
std::mutex s_statusMutex;
std::string s_status, s_path;

void SetStatus(const std::string& status, const std::string& path = "")
{
    std::lock_guard lk(s_statusMutex);
    s_status = status;
    s_path = path;
}

std::string U8Str(const fs::path& p)
{
    auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

fs::path FromU8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// ---------------------------------------------------------------- zip (stored entries)
class ZipWriter
{
public:
    explicit ZipWriter(const fs::path& path) : m_f(path, std::ios::binary) {}
    bool Ok() const { return (bool)m_f; }

    void Add(const std::string& name, const std::vector<uint8_t>& data)
    {
        Entry e{ name, (uint32_t)SDL_crc32(0, data.data(), data.size()), (uint32_t)data.size(), m_offset };
        Put32(0x04034B50);
        Put16(20);
        Put16(0x0800);   // names are UTF-8
        Put16(0);        // stored
        Put16(m_time);
        Put16(m_date);
        Put32(e.crc);
        Put32(e.size);
        Put32(e.size);
        Put16((uint16_t)name.size());
        Put16(0);
        m_f.write(name.data(), (std::streamsize)name.size());
        m_f.write((const char*)data.data(), (std::streamsize)data.size());
        m_offset += 30 + (uint32_t)name.size() + e.size;
        m_entries.push_back(std::move(e));
    }

    bool Finish()
    {
        const uint32_t cdStart = m_offset;
        uint32_t cdSize = 0;
        for (auto& e : m_entries)
        {
            Put32(0x02014B50);
            Put16(20);
            Put16(20);
            Put16(0x0800);
            Put16(0);
            Put16(m_time);
            Put16(m_date);
            Put32(e.crc);
            Put32(e.size);
            Put32(e.size);
            Put16((uint16_t)e.name.size());
            Put16(0);   // extra
            Put16(0);   // comment
            Put16(0);   // disk
            Put16(0);   // internal attributes
            Put32(0);   // external attributes
            Put32(e.offset);
            m_f.write(e.name.data(), (std::streamsize)e.name.size());
            cdSize += 46 + (uint32_t)e.name.size();
        }
        Put32(0x06054B50);
        Put16(0);
        Put16(0);
        Put16((uint16_t)m_entries.size());
        Put16((uint16_t)m_entries.size());
        Put32(cdSize);
        Put32(cdStart);
        Put16(0);
        m_f.close();
        return !m_f.fail();
    }

    void SetTime(const tm& t)
    {
        m_time = (uint16_t)((t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec / 2));
        m_date = (uint16_t)(((std::max(t.tm_year, 80) - 80) << 9) | ((t.tm_mon + 1) << 5) | t.tm_mday);
    }

private:
    struct Entry { std::string name; uint32_t crc, size, offset; };
    void Put16(uint16_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; m_f.write((const char*)b, 2); }
    void Put32(uint32_t v) { Put16((uint16_t)v); Put16((uint16_t)(v >> 16)); }

    std::ofstream m_f;
    std::vector<Entry> m_entries;
    uint32_t m_offset = 0;
    uint16_t m_time = 0, m_date = 0x21;
};

bool ReadFile(const fs::path& p, std::vector<uint8_t>& out)
{
    std::ifstream f(p, std::ios::binary);   // shared read: the log is still open for writing
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// Adds every file under dir as prefix/<relative path>; the number added.
int AddFolder(ZipWriter& zip, const fs::path& dir, const std::string& prefix)
{
    int n = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        std::vector<uint8_t> data;
        if (!it->is_regular_file(ec) || !ReadFile(it->path(), data)) continue;
        std::string rel = U8Str(fs::relative(it->path(), dir, ec));
        for (char& c : rel) if (c == '\\') c = '/';
        zip.Add(prefix + "/" + rel, data);
        n++;
    }
    return n;
}

// The save slot written last (the one being played) and the save banner: each slot is 4 MB
// of mostly real data, so all three would make the report too big for most chat apps.
int AddLatestSave(ZipWriter& zip, const fs::path& dir)
{
    std::error_code ec;
    fs::path latest;
    fs::file_time_type latestTime{};
    int n = 0;
    std::vector<uint8_t> data;
    for (auto& e : fs::directory_iterator(dir, ec))
    {
        const std::string name = U8Str(e.path().filename());
        if (!e.is_regular_file(ec)) continue;
        if (name.rfind("MSM_", 0) == 0)
        {
            auto t = e.last_write_time(ec);
            if (!ec && (latest.empty() || t > latestTime)) latest = e.path(), latestTime = t;
        }
        else if (ReadFile(e.path(), data))   // banner.bin
            zip.Add("saves/" + name, data), n++;
    }
    if (!latest.empty() && ReadFile(latest, data)) zip.Add("saves/" + U8Str(latest.filename()), data), n++;
    return n;
}

// ---------------------------------------------------------------- system.txt
#ifdef _WIN32
std::string RegString(HKEY root, const char* key, const char* value)
{
    char buf[256] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueA(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return "";
    return buf;
}

DWORD RegDword(HKEY root, const char* key, const char* value)
{
    DWORD v = 0, size = sizeof(v);
    return RegGetValueA(root, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : 0;
}
#endif

#ifdef __ANDROID__
// The line on the last failed run for system.txt (log.cpp keeps its logs until the next failed run)
std::string FailedRunText()
{
    const std::string log = Log_FailedLogPath();
    if (log.empty()) return "Last failed run: none on record\n";
    std::string when = "?";
    struct stat st{};
    tm lt{};
    char buf[32];
    if (stat(log.c_str(), &st) == 0 && localtime_r(&st.st_mtime, &lt) && strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &lt))
        when = buf;
    return std::format("Last failed run: its logs are in failed_run/ (the log ended {}; report pending: {})\n", when,
                       Log_PreviousRunFailed() ? "yes" : "no");
}
#endif

std::string SystemText(const std::string& stamp, bool withSaves)
{
    std::string s = std::format("MyRecomp - Agents {}\nReport made {}\n", (const char*)g_version, stamp);
    if (Region_Selected())
        s += std::format("Game: {} ({}, {})\n", Region_Current().gameId, Region_Current().area, Region_Current().video);
    else
        s += "Game: not installed yet (the report was made in the launcher)\n";
#ifdef _WIN32
    const char* cv = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::string build = RegString(HKEY_LOCAL_MACHINE, cv, "CurrentBuild");
    // ProductName still says "Windows 10" on Windows 11; the build number tells them apart
    std::string product = atoi(build.c_str()) >= 22000 ? "Windows 11" : "Windows 10";
    s += std::format("System: {} {} {} (build {}.{})\n", product, RegString(HKEY_LOCAL_MACHINE, cv, "EditionID"),
                     RegString(HKEY_LOCAL_MACHINE, cv, "DisplayVersion"), build, RegDword(HKEY_LOCAL_MACHINE, cv, "UBR"));
    s += std::format("Processor: {}\n", RegString(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                                                  "ProcessorNameString"));
#else
    utsname u{};
    if (uname(&u) == 0) s += std::format("System: {} {} {}\n", u.sysname, u.release, u.machine);
#endif
    s += std::format("Logical processors: {}\nMemory: {} MB\n", SDL_GetNumLogicalCPUCores(), SDL_GetSystemRAM());
    s += std::format("Graphics card in use: {}\n", Video_AdapterName());
#ifdef __ANDROID__
    s += Android_DeviceSummary() + "\n";   // the phone, the chip and the GPU driver
    s += FailedRunText();
#endif
    s += std::format("Saves included: {}\n", withSaves ? "yes" : "no");
    s += "\nThe logs list every graphics card, the settings in use and what happened while the game ran.\n";
    return s;
}

// Writes the report and sets the status. out: the zip; error: the status sentence on failure.
bool WriteReport(bool includeSaves, fs::path& out, std::string& error)
{
    auto fail = [&](const std::string& sentence) {
        SetStatus(sentence);
        error = sentence;
        return false;
    };
    time_t t = time(nullptr);
    tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    char stamp[32], human[32];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &lt);
    strftime(human, sizeof(human), "%Y-%m-%d %H:%M:%S", &lt);
#ifdef __ANDROID__
    // the drop folder, next to the logs; Host_SaveCopyAs takes a copy out of it
    const fs::path dir = (Host_DropFolder().empty() ? Paths_Data() : Host_DropFolder()) / "bug_reports";
#else
    const fs::path dir = Paths_Data() / "bug_reports";
#endif
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path path = dir / (std::string("MyRecompAgents bug report ") + stamp + ".zip");
    fs::path tmp = path;
    tmp += ".tmp";

    LOG_INFO("bug report: writing {} (saves {})", U8Str(path), includeSaves ? "included" : "not included");
    fflush(nullptr);   // the report contains the log up to this point
    ZipWriter zip(tmp);
    if (!zip.Ok())
    {
        LOG_WARN("bug report: cannot write {}", U8Str(tmp));
        return fail("The report could not be written: the game folder may be read-only.");
    }
    zip.SetTime(lt);
    zip.Add("system.txt", [&] { std::string s = SystemText(human, includeSaves); return std::vector<uint8_t>(s.begin(), s.end()); }());
    std::vector<uint8_t> data;
    // this session's log (Android: in the drop folder) and the previous session's, which log.cpp
    // keeps next to it as <name>.previous.log
    fs::path log = Log_FilePath();
    if (log.empty()) log = Paths_Data() / "MyRecompAgents.log";
    fs::path previous = log;
    previous.replace_extension(".previous" + log.extension().string());
    for (const fs::path& p : { log, previous })
        if (ReadFile(p, data)) zip.Add(U8Str(p.filename()), data);
    if (ReadFile(fs::path(Config_Path()), data)) zip.Add("config.ini", data);
#ifdef __ANDROID__
    // DXVK's d3d11 and dxgi logs of this run and of the last run (main.cpp keeps them)
    for (const fs::path& p : Android_DxvkLogFiles())
        if (ReadFile(p, data)) zip.Add("dxvk/" + U8Str(p.filename()), data);
    // the logs of the last run that ended with a fatal error or a crash, which later starts keep
    // (log.cpp, android_app.cpp); none when no run failed
    if (const fs::path failed = Log_FailedLogPath(); !failed.empty() && ReadFile(failed, data))
        zip.Add("failed_run/" + U8Str(failed.filename()), data);
    for (const fs::path& p : Android_DxvkFailedLogFiles())
        if (ReadFile(p, data)) zip.Add("failed_run/dxvk/" + U8Str(p.filename()), data);
#endif
    // this run's "Save the last 20 seconds of sound", if the player made one
    if (std::string cap = AudioOut_LastCapture(); !cap.empty()) AddFolder(zip, fs::path(cap), "sound_capture");
    int saves = 0;
    if (includeSaves) saves = AddLatestSave(zip, FromU8(SaveTransfer_OurSaveDir()));
    if (!zip.Finish())
    {
        fs::remove(tmp, ec);
        LOG_WARN("bug report: writing {} failed", U8Str(tmp));
        return fail("The report could not be written (is the disk full?).");
    }
    fs::rename(tmp, path, ec);
    if (ec)
    {
        const std::string why = ec.message();
        fs::remove(tmp, ec);
        return fail("The report could not be written: " + why);
    }
    LOG_INFO("bug report: saved ({} save files)", saves);
#ifdef __ANDROID__
    // file managers cannot open the drop folder: the player saves a copy (Host_SaveCopyAs)
    SetStatus(std::format("Made \"{}\". Save a copy of it, then send that file with a few words on what happened.", U8Str(path.filename())),
              U8Str(path));
#else
    SetStatus(std::format("Saved \"{}\" in the bug_reports folder. Send that file with a few words on what happened.",
                          U8Str(path.filename())),
              U8Str(path));
#endif
    out = path;
    return true;
}
}   // namespace

bool BugReport_Start(bool includeSaves)
{
    if (s_busy.exchange(true)) return false;
    SetStatus("Writing the report...");
    std::thread([includeSaves] {
        fs::path path;
        std::string error;
        WriteReport(includeSaves, path, error);
        s_busy = false;
    }).detach();
    return true;
}

bool BugReport_WriteNow(bool includeSaves, fs::path& out, std::string& error)
{
    out.clear();
    error.clear();
    // a report that BugReport_Start writes ends within seconds; wait up to 10 s for it
    for (int i = 0; s_busy.exchange(true); i++)
    {
        if (i == 500)
        {
            error = "Another report is being written.";
            return false;
        }
        SDL_Delay(20);
    }
    SetStatus("Writing the report...");
    const bool ok = WriteReport(includeSaves, out, error);
    s_busy = false;
    return ok;
}

bool BugReport_Busy() { return s_busy; }

std::string BugReport_Status(std::string* path)
{
    std::lock_guard lk(s_statusMutex);
    if (path) *path = s_path;
    return s_status;
}
