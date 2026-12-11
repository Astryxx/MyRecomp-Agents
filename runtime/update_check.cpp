// Update check against the project's GitHub releases (see update_check.h).
//
// GET https://api.github.com/repos/<owner>/<repo>/releases/latest returns the newest release
// that is neither a draft nor a pre-release (404 while none exists). Only its tag_name is used;
// the page that "Download page" opens is built from the tag, so nothing in the reply decides
// what gets opened. Test aids: BKR_UPDATE_URL=<url> asks another server (a local mock),
// BKR_UPDATE_VERSION=<tag> pretends this build has that version.
#include "update_check.h"
#include "config.h"
#include "log.h"
#include "version.h"
#include "input/input.h"
#ifdef __ANDROID__
#include "ui/i18n.h"
#endif
#include <SDL3/SDL.h>

#include <atomic>
#include <cstdlib>
#include <format>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif

namespace
{
constexpr const char* kRepo = "Astryxx/MyRecomp-Agents";

std::mutex s_mutex;
UpdateInfo s_info;
std::atomic<bool> s_running{ false };
bool s_dismissed = false;
bool s_noticeTaken = false;

// Converts "v1.2.3", "1.2" or "v1.2.3-4-gabcdef-dirty" to numbers, for example {1,2,3,1}. Returns
// false if the text does not start with a number. out[3] is 0 for a pre-release ("v1.0.0-beta.1":
// a '-' and a letter after the numbers), so that it is older than its release, or else 1. The
// "-4-g..." of git describe identifies commits after a release. Pre-releases are not compared with
// each other, because GitHub does not give them as the latest release.
bool ParseVersion(const std::string& s, int out[4])
{
    size_t i = (!s.empty() && (s[0] == 'v' || s[0] == 'V')) ? 1 : 0;
    if (i >= s.size() || !isdigit((unsigned char)s[i])) return false;
    out[0] = out[1] = out[2] = 0;
    out[3] = 1;
    for (int part = 0; part < 3 && i < s.size() && isdigit((unsigned char)s[i]); part++)
    {
        int v = 0;
        while (i < s.size() && isdigit((unsigned char)s[i])) v = v * 10 + (s[i++] - '0');
        out[part] = v;
        if (i < s.size() && s[i] == '.') i++;
        else break;
    }
    if (i + 1 < s.size() && s[i] == '-' && isalpha((unsigned char)s[i + 1])) out[3] = 0;
    return true;
}

bool Newer(const int a[4], const int b[4])   // a > b
{
    for (int i = 0; i < 4; i++)
        if (a[i] != b[i]) return a[i] > b[i];
    return false;
}

std::string CurrentVersion()
{
    const char* v = getenv("BKR_UPDATE_VERSION");
    return v ? v : g_version;
}

// A tag safe to put in a URL (letters, digits, . _ -)
bool SafeTag(const std::string& t)
{
    if (t.empty() || t.size() > 64) return false;
    for (char c : t)
        if (!isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-') return false;
    return true;
}

// Value of the first "key": "string" in a JSON text (enough for tag_name, which GitHub puts
// at the top level before any nested object that could hold the same key).
std::string JsonString(const std::string& j, const char* key)
{
    std::string k = std::string("\"") + key + "\"";
    size_t p = j.find(k);
    if (p == std::string::npos) return {};
    p = j.find(':', p + k.size());
    if (p == std::string::npos) return {};
    p = j.find('"', p);
    if (p == std::string::npos) return {};
    size_t e = j.find('"', p + 1);
    if (e == std::string::npos) return {};
    return j.substr(p + 1, e - p - 1);
}

#ifdef _WIN32
bool HttpGet(const std::string& url, int& status, std::string& body, std::string& err)
{
    std::wstring wurl(url.begin(), url.end());
    wchar_t host[256] = {}, path[2048] = {};
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { err = "bad address"; return false; }
    HINTERNET s = WinHttpOpen(L"MyRecompAgents-update-check", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = std::format("no connection (error {})", GetLastError()); return false; }
    WinHttpSetTimeouts(s, 8000, 8000, 8000, 8000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr))
    {
        DWORD code = 0, len = sizeof(code);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len,
                            WINHTTP_NO_HEADER_INDEX);
        status = (int)code;
        for (;;)
        {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(r, &avail) || avail == 0) break;
            size_t old = body.size();
            body.resize(old + avail);
            DWORD got = 0;
            if (!WinHttpReadData(r, body.data() + old, avail, &got)) { body.resize(old); break; }
            body.resize(old + got);
            if (body.size() > (1u << 20)) break;   // a release reply is a few KB
        }
        ok = true;
    }
    else
        err = std::format("no connection (error {})", GetLastError());
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}
#else
bool HttpGet(const std::string&, int&, std::string&, std::string& err)
{
    err = "not available on this system";
    return false;
}
#endif

void Set(UpdateState st, std::string latest, std::string msg)
{
    std::lock_guard lk(s_mutex);
    s_info.state = st;
    s_info.latest = std::move(latest);
    s_info.message = std::move(msg);
}

void Run()
{
    const char* over = getenv("BKR_UPDATE_URL");
    std::string url = over ? over : std::format("https://api.github.com/repos/{}/releases/latest", kRepo);
    int status = 0;
    std::string body, err;
    if (!HttpGet(url, status, body, err))
    {
        LOG_INFO("update check: {}", err);
        Set(UpdateState::Failed, "", "Could not reach GitHub: " + err);
    }
    else if (status == 404)
    {
        LOG_INFO("update check: no release published yet");
        Set(UpdateState::Failed, "", "No release has been published yet.");
    }
    else if (status != 200)
    {
        LOG_INFO("update check: HTTP {}", status);
        Set(UpdateState::Failed, "", std::format("GitHub answered {} (try again later).", status));
    }
    else
    {
        std::string tag = JsonString(body, "tag_name");
        int latest[4], cur[4];
        std::string current = CurrentVersion();
        if (!SafeTag(tag) || !ParseVersion(tag, latest))
        {
            LOG_INFO("update check: no usable tag in the reply");
            Set(UpdateState::Failed, "", "The release list could not be read.");
        }
        else if (!ParseVersion(current, cur))
        {
            LOG_INFO("update check: latest {}, this is a development build ({})", tag, current);
            Set(UpdateState::UpToDate, tag, std::format("Latest release: {} (this is a development build, {}).", tag, current));
        }
        else if (Newer(latest, cur))
        {
            LOG_INFO("update check: {} is available (this build {})", tag, current);
            Set(UpdateState::Available, tag, std::format("Version {} is available (you have {}).", tag, current));
        }
        else
        {
            LOG_INFO("update check: up to date ({}, latest {})", current, tag);
            Set(UpdateState::UpToDate, tag, std::format("Up to date ({}).", current));
        }
    }
    s_running = false;
}

void Start()
{
    if (s_running.exchange(true)) return;
    Set(UpdateState::Checking, "", "Checking...");
    std::thread(Run).detach();
}
}   // namespace

bool Update_CanCheck()
{
#ifdef __ANDROID__
    return false;   // no HTTPS code on Android yet (HttpGet)
#else
    return true;
#endif
}

void Update_CheckAtStartup()
{
#ifdef __ANDROID__
    LOG_INFO("update check skipped: not available on Android yet");
    return;
#endif
    if (!g_config.updateCheck) return;
    if (Input_ScriptActive() && !getenv("BKR_UPDATE_URL")) return;   // test runs stay offline
    int v[4];
    if (!ParseVersion(CurrentVersion(), v))
    {
        LOG_INFO("update check skipped: development build ({})", CurrentVersion());
        return;
    }
    Start();
}

void Update_CheckNow()
{
    {
        std::lock_guard lk(s_mutex);
        s_dismissed = false;
    }
#ifdef __ANDROID__
    // the state says so instead of "Could not reach GitHub" (TR is safe on any thread)
    Set(UpdateState::Failed, "", TR("Checking for updates is not available on Android yet."));
    return;
#endif
    Start();
}

UpdateInfo Update_Get()
{
    std::lock_guard lk(s_mutex);
    return s_info;
}

bool Update_ShouldNotify()
{
    std::lock_guard lk(s_mutex);
    return s_info.state == UpdateState::Available && !s_dismissed && s_info.latest != g_config.updateSkipVersion;
}

void Update_Dismiss()
{
    std::lock_guard lk(s_mutex);
    s_dismissed = true;
}

void Update_SkipThisVersion()
{
    {
        std::lock_guard lk(s_mutex);
        g_config.updateSkipVersion = s_info.latest;
    }
    Config_Save();
}

void Update_OpenPage()
{
    std::string tag = Update_Get().latest;
    std::string url = SafeTag(tag) ? std::format("https://github.com/{}/releases/tag/{}", kRepo, tag)
                                   : std::format("https://github.com/{}/releases", kRepo);
    if (!SDL_OpenURL(url.c_str())) LOG_WARN("opening {} failed: {}", url, SDL_GetError());
}

bool Update_TakeNotice(std::string& title, std::string& detail)
{
    if (!Update_ShouldNotify()) return false;
    std::lock_guard lk(s_mutex);
    if (s_noticeTaken) return false;
    s_noticeTaken = true;
#ifdef __ANDROID__
    // No F1 on a phone. The overlay calls this on its UI thread, where TR works.
    title = TRF("Update available: {0}", { s_info.latest });
    detail = TR("The gear button or Back opens the menu. System > Updates opens the download page.");
#else
    title = "Update available: " + s_info.latest;
    detail = "F1 > System > Updates opens the download page.";
#endif
    return true;
}

const char* Update_RepoName() { return kRepo; }

bool Update_CanInstall()
{
#ifdef _WIN32
    return true;   // update_install.cpp: WinHTTP, BCrypt and tar.exe
#else
    return false;
#endif
}

bool Update_IsNewer(const std::string& a, const std::string& b)
{
    int va[4], vb[4];
    return ParseVersion(a, va) && ParseVersion(b, vb) && Newer(va, vb);
}

std::string Update_CurrentVersion() { return CurrentVersion(); }
