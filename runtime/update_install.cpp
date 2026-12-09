// Automatic updates: download, check and install a newer release (see update_check.h).
//
// What is fetched is decided by the release tag alone (update_check.cpp accepts only tags made of
// letters, digits, '.', '_' and '-'): the zip and its checksum are the release's own files,
//   https://github.com/<repo>/releases/download/<tag>/MyRecompAgents-<tag>-windows-x64.zip
//   ... and the same name + ".sha256" (written by tools/package.ps1),
// over HTTPS (GitHub redirects to its file server; never to plain HTTP). The zip must match the
// SHA-256 in the .sha256 file before anything is unpacked.
//
// Everything happens in update/ next to the exe (the same drive, so files can be moved, not
// copied):
//   update/download/   the zip and its checksum while downloading (deleted once unpacked)
//   update/staged/     the unpacked release, with READY (its tag) once it passed every check
//   update/old-N/      the program files it replaced, deleted at the next start
// Installing moves each top-level item of the release into place (Windows lets a running exe and
// its loaded DLLs be renamed), keeping the replaced one in old-N; any failure moves everything
// back. Never touched: game/ (the player's disc data), and everything the release doesn't contain
// (config.ini, saves, the built game in module/, logs, screenshots). The shader cache is merged:
// new compiled shaders are added and the key lists appended (duplicate keys are dropped when the
// game loads them), so shaders compiled on this PC stay. After the restart the game's rebuild key
// no longer matches, and the launcher rebuilds the game for the new version, as after any update.
//
// Test aids: BKR_UPDATE_DOWNLOAD=<base url> fetches <base url>/<file name> instead (a local
// mock; plain http allowed only then), with BKR_UPDATE_URL and BKR_UPDATE_VERSION
// (update_check.cpp).
#include "update_check.h"
#include "log.h"
#include "kernel/host.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "winhttp.lib")
#endif

namespace fs = std::filesystem;

void Input_StopRumble();   // input/input.cpp

namespace
{
constexpr uint64_t kMaxZip = 1ull << 30;   // a release zip is under 100 MB
constexpr const char* kExeName = "MyRecompAgents.exe";

std::mutex s_mutex;
InstallInfo s_inst;
std::atomic<bool> s_busy{ false };
std::atomic<bool> s_cancel{ false };

fs::path Root() { return Host_ExePath().parent_path(); }
fs::path UpdateDir() { return Root() / "update"; }
std::string ZipName(const std::string& tag) { return std::format("MyRecompAgents-{}-windows-x64.zip", tag); }

void SetState(InstallState st, std::string msg)
{
    std::lock_guard lk(s_mutex);
    s_inst.state = st;
    s_inst.message = std::move(msg);
}

void SetProgress(uint64_t done, uint64_t total)
{
    std::lock_guard lk(s_mutex);
    s_inst.done = done;
    s_inst.total = total;
}

std::string AssetUrl(const std::string& tag, const std::string& name)
{
    if (const char* base = std::getenv("BKR_UPDATE_DOWNLOAD")) return std::format("{}/{}", base, name);
    return std::format("https://github.com/{}/releases/download/{}/{}", Update_RepoName(), tag, name);
}

void RemoveAll(const fs::path& p)
{
    std::error_code ec;
    fs::remove_all(p, ec);
}

std::string ReadSmall(const fs::path& p, size_t max)
{
    std::ifstream f(p, std::ios::binary);
    std::string s(max, '\0');
    f.read(s.data(), (std::streamsize)max);
    s.resize((size_t)f.gcount());
    return s;
}

bool WriteText(const fs::path& p, const std::string& s)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << s;
    return (bool)f;
}

#ifdef _WIN32
std::wstring Widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::string LastError(const char* what)
{
    return std::format("{} (error {})", what, GetLastError());
}

// GET url into dest (via dest.part), at most maxBytes; progress updates the download bar.
bool Download(const std::string& url, const fs::path& dest, uint64_t maxBytes, bool progress, std::string& err)
{
    std::wstring wurl = Widen(url);
    wchar_t host[256] = {}, path[2048] = {};
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { err = "bad address"; return false; }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && !std::getenv("BKR_UPDATE_DOWNLOAD")) { err = "not an HTTPS address"; return false; }
    HINTERNET s = WinHttpOpen(L"MyRecompAgents-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = LastError("no connection"); return false; }
    WinHttpSetTimeouts(s, 10000, 15000, 15000, 30000);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    bool ok = false;
    fs::path part = dest;
    part += ".part";
    if (!r || !WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(r, nullptr))
        err = LastError("could not reach GitHub");
    else
    {
        DWORD code = 0, len = sizeof(code);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len,
                            WINHTTP_NO_HEADER_INDEX);
        wchar_t lenText[32] = {};
        DWORD lenSize = sizeof(lenText);
        uint64_t total = 0;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenText, &lenSize, WINHTTP_NO_HEADER_INDEX))
            total = _wcstoui64(lenText, nullptr, 10);
        if (code == 404) err = "the release has no file for Windows";
        else if (code != 200) err = std::format("GitHub answered {}", code);
        else if (total > maxBytes) err = "the file is larger than expected";
        else
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            if (!out) err = "could not write in the game's folder";
            uint64_t got = 0;
            std::vector<char> buf(1 << 16);
            if (progress) SetProgress(0, total);
            while (out)
            {
                if (s_cancel) { err = "cancelled"; break; }
                DWORD n = 0;
                if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &n)) { err = LastError("the download broke off"); break; }
                if (n == 0)
                {
                    if (total && got != total) err = "the download broke off";
                    else ok = true;
                    break;
                }
                got += n;
                if (got > maxBytes) { err = "the file is larger than expected"; break; }
                out.write(buf.data(), n);
                if (progress) SetProgress(got, total);
            }
            if (ok && !out.flush()) { ok = false; err = "could not write in the game's folder (is the disk full?)"; }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    std::error_code ec;
    if (ok)
    {
        fs::rename(part, dest, ec);
        if (ec) { ok = false; err = "could not write in the game's folder"; }
    }
    if (!ok) fs::remove(part, ec);
    return ok;
}

// Lowercase hex SHA-256 of a file, "" on failure.
std::string Sha256File(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    std::string hex;
    if (BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0)
    {
        std::vector<char> buf(1 << 20);
        bool ok = true;
        while (ok && f)
        {
            f.read(buf.data(), (std::streamsize)buf.size());
            if (f.gcount() > 0) ok = BCryptHashData(h, (PUCHAR)buf.data(), (ULONG)f.gcount(), 0) >= 0;
        }
        unsigned char d[32];
        if (ok && f.eof() && BCryptFinishHash(h, d, 32, 0) >= 0)
            for (unsigned char b : d) hex += std::format("{:02x}", b);
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return hex;
}

// Unpacks update/download/<zip> into update/staged with Windows' own tar.exe (in Windows 10 since
// 1803; it refuses ".." and absolute paths). Started in update/ with relative paths, so the
// folder's name never passes through tar's 8-bit command line.
bool Unpack(const std::string& zip, std::string& err)
{
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    fs::path tar = fs::path(sys) / "tar.exe";
    if (!fs::exists(tar)) { err = "this version of Windows can't unpack it (tar.exe is missing)"; return false; }
    std::wstring cmd = L"\"" + tar.wstring() + L"\" -xf \"download\\" + Widen(zip) + L"\" -C staged";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    std::wstring dir = UpdateDir().wstring();
    if (!CreateProcessW(tar.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi))
    {
        err = LastError("could not start tar.exe");
        return false;
    }
    CloseHandle(pi.hThread);
    while (WaitForSingleObject(pi.hProcess, 200) == WAIT_TIMEOUT)
        if (s_cancel) TerminateProcess(pi.hProcess, 1);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (s_cancel) { err = "cancelled"; return false; }
    if (code != 0) { err = std::format("the zip could not be unpacked (tar.exe {})", code); return false; }
    return true;
}
#else
bool Download(const std::string&, const fs::path&, uint64_t, bool, std::string& err) { err = "not available on this system"; return false; }
std::string Sha256File(const fs::path&) { return {}; }
bool Unpack(const std::string&, std::string& err) { err = "not available on this system"; return false; }
#endif

// The unpacked release: one folder, MyRecompAgents/, with the exe and SDL3.dll, and nothing in it
// but plain files and folders (no links that could point outside).
bool CheckStaged(const fs::path& staged, std::string& err)
{
    std::error_code ec;
    int top = 0;
    for (auto& e : fs::directory_iterator(staged, ec))
        if (++top > 1 || e.path().filename() != "MyRecompAgents") { err = "the zip is not a MyRecomp - Agents release"; return false; }
    fs::path src = staged / "MyRecompAgents";
    if (!fs::is_regular_file(src / kExeName, ec) || !fs::is_regular_file(src / "SDL3.dll", ec))
    {
        err = "the zip is not a MyRecomp - Agents release";
        return false;
    }
    for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        auto t = it->symlink_status(ec).type();
        if (t != fs::file_type::regular && t != fs::file_type::directory) { err = "the zip holds a link"; return false; }
    }
    if (ec) { err = "the unpacked files could not be read"; return false; }
    return true;
}

void Fail(const std::string& tag, const std::string& msg)
{
    LOG_WARN("update {}: {}", tag, msg);
    RemoveAll(UpdateDir() / "staged");
    RemoveAll(UpdateDir() / "download");
    if (msg == "cancelled") SetState(InstallState::Idle, "Download cancelled.");
    else SetState(InstallState::Failed, "The update failed: " + msg + ".");
    s_busy = false;
}

void DownloadThread(std::string tag)
{
    const fs::path ud = UpdateDir(), dl = ud / "download", staged = ud / "staged";
    const std::string zip = ZipName(tag);
    std::error_code ec;
    RemoveAll(staged);
    RemoveAll(dl);
    fs::create_directories(dl, ec);
    if (ec) return Fail(tag, "could not write in the game's folder (" + ec.message() + ")");
    LOG_INFO("update {}: downloading {}", tag, AssetUrl(tag, zip));
    std::string err;
    if (!Download(AssetUrl(tag, zip + ".sha256"), dl / (zip + ".sha256"), 4096, false, err))
        return Fail(tag, "the checksum file: " + err);
    // "<64 hex digits>  <name>" (sha256sum's format)
    std::string want = ReadSmall(dl / (zip + ".sha256"), 4096);
    if (want.size() >= 3 && (unsigned char)want[0] == 0xEF) want.erase(0, 3);   // a UTF-8 BOM
    want = want.substr(0, std::min<size_t>(want.size(), 64));
    std::transform(want.begin(), want.end(), want.begin(), [](char ch) { return (char)tolower((unsigned char)ch); });
    if (want.size() != 64 || want.find_first_not_of("0123456789abcdef") != std::string::npos)
        return Fail(tag, "the checksum file could not be read");
    if (!Download(AssetUrl(tag, zip), dl / zip, kMaxZip, true, err)) return Fail(tag, err);

    SetState(InstallState::Verifying, "Checking the download...");
    std::string got = Sha256File(dl / zip);
    if (got != want)
    {
        LOG_WARN("update {}: SHA-256 {} instead of {}", tag, got, want);
        return Fail(tag, "the download is damaged (its checksum doesn't match); try again");
    }
    SetState(InstallState::Extracting, "Unpacking...");
    fs::create_directories(staged, ec);
    if (!Unpack(zip, err)) return Fail(tag, err);
    if (!CheckStaged(staged, err)) return Fail(tag, err);
    if (!WriteText(staged / "READY", tag)) return Fail(tag, "could not write in the game's folder");
    RemoveAll(dl);
    LOG_INFO("update {}: downloaded, checked and unpacked; installs at the next start", tag);
    SetState(InstallState::Ready, std::format("Version {} is ready. It installs when the game starts again.", tag));
    s_busy = false;
}

#ifdef _WIN32
bool Move(const fs::path& from, const fs::path& to) { return MoveFileExW(from.c_str(), to.c_str(), 0) != 0; }
#else
bool Move(const fs::path& from, const fs::path& to) { std::error_code ec; fs::rename(from, to, ec); return !ec; }
#endif

// The release's shader cache into ours: compiled shaders we lack are added, key lists appended.
void MergeShaderCache(const fs::path& from, const fs::path& to)
{
    std::error_code ec;
    fs::create_directories(to, ec);
    int added = 0;
    for (auto& e : fs::directory_iterator(from, ec))
    {
        if (!e.is_regular_file(ec)) continue;
        fs::path dst = to / e.path().filename();
        std::string name = e.path().filename().string();
        if (name.size() > 9 && name.ends_with("_keys.bin"))
        {
            std::ifstream in(e.path(), std::ios::binary);
            std::ofstream out(dst, std::ios::binary | std::ios::app);
            out << in.rdbuf();
        }
        else if (!fs::exists(dst, ec) && fs::copy_file(e.path(), dst, ec))
            added++;
    }
    LOG_INFO("update: shader cache merged ({} shaders added)", added);
}

// Moves the staged release into place. True when installed (tag = its version); false with err
// empty when there was nothing to install.
bool InstallStaged(std::string& tag, std::string& err)
{
    const fs::path root = Root(), ud = UpdateDir(), staged = ud / "staged", src = staged / "MyRecompAgents";
    std::error_code ec;
    if (!fs::exists(staged / "READY", ec)) return false;
    tag = ReadSmall(staged / "READY", 64);
    if (!Update_IsNewer(tag, Update_CurrentVersion()))
    {
        LOG_INFO("update: {} is not newer than this version ({}); not installed", tag, Update_CurrentVersion());
        RemoveAll(staged);
        return false;
    }
    std::vector<fs::path> items;
    for (auto& e : fs::directory_iterator(src, ec))
    {
        fs::path n = e.path().filename();
        if (n != "game" && n != "shadercache") items.push_back(n);
    }
    // the exe and SDL3.dll last, so a failure is most likely found before they move
    std::stable_partition(items.begin(), items.end(), [](const fs::path& n) { return n != kExeName && n != "SDL3.dll"; });
    const fs::path old = ud / std::format("old-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    fs::create_directories(old, ec);
    std::vector<std::pair<fs::path, fs::path>> moved;
    auto rollback = [&] {
        for (auto it = moved.rbegin(); it != moved.rend(); ++it)
            if (!Move(it->second, it->first)) LOG_ERROR("update: could not move {} back", it->second.string());
    };
    for (auto& n : items)
    {
        fs::path dst = root / n;
        if (fs::exists(fs::symlink_status(dst, ec)))
        {
            if (!Move(dst, old / n))
            {
                err = std::format("{} is in use", n.string());
                rollback();
                return false;
            }
            moved.push_back({ dst, old / n });
        }
        if (!Move(src / n, dst))
        {
            err = std::format("{} could not be replaced", n.string());
            rollback();
            return false;
        }
        moved.push_back({ src / n, dst });
    }
    if (fs::is_directory(src / "shadercache", ec)) MergeShaderCache(src / "shadercache", root / "shadercache");
    LOG_INFO("update: installed {} ({} items replaced; the old ones are in {})", tag, items.size(), old.string());
    RemoveAll(staged);
    return true;
}

// Starts the new exe with this run's arguments, without --skip-launcher (the launcher rebuilds
// the game for the new version).
bool StartNewVersion()
{
#ifdef _WIN32
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring exe = (Root() / kExeName).wstring();
    std::wstring cmd = L"\"" + exe + L"\"";
    for (int i = 1; argv && i < argc; i++)
    {
        std::wstring a = argv[i];
        if (a == L"--skip-launcher") continue;
        if (a.find_first_of(L" \t\"") == std::wstring::npos && !a.empty()) cmd += L" " + a;
        else
        {
            std::wstring q;
            for (wchar_t ch : a) { if (ch == L'"') q += L'\\'; q += ch; }
            cmd += L" \"" + q + L"\"";
        }
    }
    if (argv) LocalFree(argv);
    _putenv_s("BKR_RESTARTED", "1");   // the new version adds to this log
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        LOG_ERROR("update: could not start the new version (error {})", GetLastError());
        _putenv_s("BKR_RESTARTED", "");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    return false;
#endif
}

[[noreturn]] void ExitForNewVersion()
{
    Input_StopRumble();
    fflush(nullptr);
    _Exit(0);
}

// The old version's files and download leftovers; the previous process may still be exiting.
void CleanUp()
{
    const fs::path ud = UpdateDir();
    std::error_code ec;
    if (!fs::exists(ud, ec)) return;
    for (int attempt = 0; attempt < 10; attempt++)
    {
        bool left = false;
        for (auto& e : fs::directory_iterator(ud, ec))
        {
            std::string n = e.path().filename().string();
            if (n.starts_with("old-") || n == "download")
            {
                std::error_code rec;
                fs::remove_all(e.path(), rec);
                left |= (bool)rec;
            }
        }
        if (!left) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    if (fs::is_empty(ud, ec)) fs::remove(ud, ec);
}
}   // namespace

void Update_Download()
{
    UpdateInfo u = Update_Get();
    if (u.state != UpdateState::Available) return;
    if (s_busy.exchange(true)) return;
    s_cancel = false;
    {
        std::lock_guard lk(s_mutex);
        s_inst = {};
        s_inst.state = InstallState::Downloading;
        s_inst.version = u.latest;
        s_inst.message = std::format("Downloading {}...", u.latest);
    }
    std::thread(DownloadThread, u.latest).detach();
}

void Update_CancelDownload() { s_cancel = true; }

InstallInfo Update_InstallGet()
{
    std::lock_guard lk(s_mutex);
    return s_inst;
}

bool Update_RestartToInstall(std::string& err)
{
    if (Update_InstallGet().state != InstallState::Ready) { err = "No update is downloaded."; return false; }
    std::string tag;
    if (!InstallStaged(tag, err))
    {
        if (err.empty()) err = "The downloaded update is no longer newer than this version.";
        else err = "The update could not be installed: " + err + ". Nothing was changed; it is tried again at the next start.";
        LOG_WARN("update: {}", err);
        SetState(InstallState::Failed, err);
        return false;
    }
    if (!StartNewVersion())
    {
        err = std::format("Version {} is installed, but the game could not start again: close it and start it.", tag);
        SetState(InstallState::Failed, err);
        return false;
    }
    LOG_INFO("update: restarting into {}", tag);
    ExitForNewVersion();
}

void Update_InstallPendingAtStart()
{
    std::string tag, err;
    if (InstallStaged(tag, err))
    {
        if (StartNewVersion())
        {
            LOG_INFO("update: restarting into {}", tag);
            ExitForNewVersion();
        }
    }
    else if (!err.empty())
    {
        // kept for the next start (a file may be held by another program for a moment); the
        // launcher and F1 show why
        LOG_WARN("update: the downloaded update could not be installed: {}; this version keeps running", err);
        std::lock_guard lk(s_mutex);
        s_inst.state = InstallState::Failed;
        s_inst.version = tag;
        s_inst.message = std::format("Version {} could not be installed: {}. It is tried again at the next start.", tag, err);
    }
    std::thread(CleanUp).detach();
}
