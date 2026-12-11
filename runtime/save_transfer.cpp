#include "kernel/paths.h"
#include "save_transfer.h"
#include "log.h"
#include "region.h"
#include "kernel/host.h"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>

namespace fs = std::filesystem;

std::string g_nandDir;
std::string g_appRoot;

namespace
{
// The installed release's save folder, "title/00010000/52365145/data" for R6QE (USA),
// 52355850 for R5XP (Europe), 5235584a for R5XJ (Japan). R6QE's until a release is selected
// (the launcher's settings before the game is installed).
std::string TitleData()
{
    return Region_Selected() ? Region_TitleDataDir().substr(1) : std::string("title/00010000/52365145/data");
}
std::string ReleaseName() { return Region_Selected() ? Region_Current().name : "USA"; }

fs::path U8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
// before main has set them (the launcher): the folder next to the exe and its nand/
fs::path Root() { return g_appRoot.empty() ? Paths_Data() : U8(g_appRoot); }
fs::path Nand() { return g_nandDir.empty() ? Root() / "nand" : U8(g_nandDir); }
std::string Str(const fs::path& p)
{
    auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

// True if the folder holds at least one of the game's save slots.
bool HasSave(const fs::path& dir)
{
    std::error_code ec;
    for (const char* f : { "MSM_00.bin", "MSM_01.bin", "MSM_02.bin" })
        if (fs::is_regular_file(dir / f, ec)) return true;
    return false;
}

std::string Stamp()
{
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d_%H%M%S", &tm);
    return buf;
}

// Copies the regular files of `from` into `to` (created). Returns the number copied, -1 on error.
int CopyFiles(const fs::path& from, const fs::path& to, std::string& err)
{
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) { err = "cannot create " + Str(to) + ": " + ec.message(); return -1; }
    int n = 0;
    for (auto& e : fs::directory_iterator(from, ec))
    {
        if (!e.is_regular_file()) continue;
        fs::copy_file(e.path(), to / e.path().filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) { err = "cannot copy " + Str(e.path().filename()) + ": " + ec.message(); return -1; }
        n++;
    }
    if (ec) { err = "cannot read " + Str(from) + ": " + ec.message(); return -1; }
    return n;
}

// Copies `dir`'s files to <root>/save_backups/<time><suffix>/ (nothing to do when it has none).
bool Backup(const fs::path& dir, const std::string& suffix, std::string& where, std::string& err)
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || fs::is_empty(dir, ec)) return true;
    fs::path to = Root() / "save_backups" / (Stamp() + suffix);
    if (CopyFiles(dir, to, err) < 0) return false;
    where = Str(to);
    return true;
}
}   // namespace

std::string SaveTransfer_OurSaveDir() { return Str((Nand() / TitleData()).make_preferred()); }

std::vector<DolphinUser> SaveTransfer_FindDolphin()
{
    std::vector<DolphinUser> out;
    std::vector<fs::path> candidates;
#ifdef _WIN32
    if (const char* a = getenv("APPDATA")) candidates.push_back(U8(a) / "Dolphin Emulator");
    if (const char* u = getenv("USERPROFILE")) candidates.push_back(U8(u) / "Documents" / "Dolphin Emulator");
#else
    if (const char* h = getenv("HOME"))
    {
        candidates.push_back(U8(h) / ".local/share/dolphin-emu");
        candidates.push_back(U8(h) / ".dolphin-emu");
    }
#endif
    std::error_code ec;
    for (auto& c : candidates)
        if (fs::is_directory(c / "Wii", ec) || fs::is_directory(c / "Config", ec))
            out.push_back({ Str(c), HasSave(c / "Wii" / TitleData()) });
    return out;
}

std::string SaveTransfer_FindSaveDir(const std::string& path)
{
    fs::path p = U8(path);
    for (fs::path d : { p / "Wii" / TitleData(), p / TitleData(), p / "data", p })
        if (HasSave(d)) return Str(d);
    return {};
}

bool SaveTransfer_StageImport(const std::string& path, std::string& message)
{
    std::string src = SaveTransfer_FindSaveDir(path);
    if (src.empty())
    {
        message = "No MySims Agents (" + ReleaseName() + ") save found there. Pick a Dolphin user folder, a Wii NAND folder, or the folder "
                  "with MSM_00.bin.";
        return false;
    }
    fs::path stage = Root() / "save_import";
    std::error_code ec;
    fs::remove_all(stage, ec);
    std::string err;
    int n = CopyFiles(U8(src), stage, err);
    if (n <= 0)
    {
        message = "Import failed: " + (n == 0 ? std::string("no files") : err);
        fs::remove_all(stage, ec);
        return false;
    }
    LOG_INFO("save import: {} files staged from {}", n, src);
    message = std::format("{} files from {} will replace your saves at the next start.", n, src);
    return true;
}

void SaveTransfer_ApplyPending()
{
    fs::path stage = Root() / "save_import";
    std::error_code ec;
    if (!fs::is_directory(stage, ec) || !HasSave(stage)) return;
    fs::path ours = Nand() / TitleData();
    std::string where, err;
    if (!Backup(ours, "", where, err))
    {
        LOG_ERROR("save import: backup failed ({}); import not applied", err);
        return;
    }
    if (!where.empty()) LOG_INFO("save import: previous saves backed up to {}", where);
    // the import replaces all slots; it removes a slot that is not in the imported data
    for (const char* f : { "MSM_00.bin", "MSM_01.bin", "MSM_02.bin", "banner.bin" }) fs::remove(ours / f, ec);
    int n = CopyFiles(stage, ours, err);
    if (n < 0)
    {
        LOG_ERROR("save import: {}; restore from {}", err, where);
        return;
    }
    fs::remove_all(stage, ec);
    LOG_INFO("save import: {} files applied to {}", n, Str(ours));
}

bool SaveTransfer_Export(const std::string& dolphinUser, std::string& message)
{
    fs::path ours = Nand() / TitleData();
    if (!HasSave(ours))
    {
        message = "There is no save to export yet.";
        return false;
    }
    fs::path theirs = U8(dolphinUser) / "Wii" / TitleData();
    std::string where, err;
    if (!Backup(theirs, "_dolphin", where, err))
    {
        message = "Export failed: " + err;
        return false;
    }
    std::error_code ec;
    for (const char* f : { "MSM_00.bin", "MSM_01.bin", "MSM_02.bin", "banner.bin" }) fs::remove(theirs / f, ec);
    int n = CopyFiles(ours, theirs, err);
    if (n < 0)
    {
        message = "Export failed: " + err + (where.empty() ? "" : "; Dolphin's saves are in " + where);
        return false;
    }
    LOG_INFO("save export: {} files to {}{}", n, Str(theirs), where.empty() ? "" : " (Dolphin's backed up to " + where + ")");
    message = std::format("Exported {} files to Dolphin.", n) + (where.empty() ? "" : " Dolphin's old saves: " + where);
    return true;
}
