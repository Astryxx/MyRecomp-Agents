// First-run installer: asks for the disc image and installs the game data from it. Dialogs
// are SDL's (native message boxes and file picker); the progress is drawn by the launcher.
#include "ui/i18n.h"
#include "install_ui.h"
#include "install/install.h"
#include "install/releases.h"
#include "kernel/host.h"
#include "kernel/paths.h"
#include "log.h"
#ifdef __ANDROID__
#include "gx/thread_stack.h"
#include "ui/settings_ui.h"
#endif

#include <SDL3/SDL.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace
{
constexpr const char* kTitle = "MyRecomp - Agents";

enum class Answer { Yes, No, Cancel };

// buttons: "yes|no|cancel", "ok|cancel" or "ok"
Answer Ask(SDL_Window* parent, SDL_MessageBoxFlags icon, const std::string& text, const char* buttons)
{
    std::string b = buttons;
    std::vector<SDL_MessageBoxButtonData> bd;
    auto add = [&](const char* id, int value, const char* label, SDL_MessageBoxButtonFlags f) {
        if (b.find(id) != std::string::npos) bd.push_back({ f, value, label });
    };
    add("yes", (int)Answer::Yes, TR("Yes"), SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT);
    add("ok", (int)Answer::Yes, "OK", SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT);
    add("no", (int)Answer::No, TR("No"), 0);
    add("cancel", (int)Answer::Cancel, TR("Cancel"), SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT);
    SDL_MessageBoxData data{ icon, parent, kTitle, text.c_str(), (int)bd.size(), bd.data(), nullptr };
    int pressed = (int)Answer::Cancel;
#ifdef __ANDROID__
    // one message box at a time (SDL's Java message box has one shared result)
    pressed = Host_ShowMessageBox(data);
    if (pressed < 0) return Answer::Cancel;
#else
    if (!SDL_ShowMessageBox(&data, &pressed)) return Answer::Cancel;
#endif
    return (Answer)pressed;
}

// The native file picker; SDL reports the choice through a callback while events are pumped.
// Android: the picker returns a content:// URI, which install.cpp reads through SDL.
bool PickImage(SDL_Window* parent, fs::path& out)
{
#ifdef __ANDROID__
    // Android filters by MIME type, and most disc image types have none: any file, and nod checks
    // it. The wait also ends when Android loses the answer (settings_ui.h).
    std::string path;
    if (!SettingsUI_PickFile(parent, path)) return false;
    out = fs::u8path(path);
    return true;
#else
    struct Pick { std::atomic<bool> done{ false }; std::string path; } pick;
    // local: the wait below keeps it alive until the callback (labels follow the current language)
    const SDL_DialogFileFilter filters[] = { { TR("Wii disc images"), "iso;rvz;wia;wbfs;ciso;gcz;nfs" }, { TR("All files"), "*" } };
    SDL_ShowOpenFileDialog(
        [](void* user, const char* const* files, int) {
            auto* p = (Pick*)user;
            if (files && files[0]) p->path = files[0];
            p->done = true;
        },
        &pick, parent, filters, 2, nullptr, false);
    while (!pick.done)
    {
        SDL_PumpEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (pick.path.empty()) return false;
    out = fs::u8path(pick.path);
    return true;
#endif
}

// The file name to show. Android: a content:// URI from the file picker ends with an encoded
// document ID, such as "primary%3ADownload%2FMySims.iso": the decoded part after the last '/' or
// ':' is usually the file name.
std::string DisplayName(const fs::path& image)
{
#ifdef __ANDROID__
    const std::string s = (const char*)image.u8string().c_str();
    if (s.starts_with("content://"))
    {
        std::string d;
        for (size_t i = 0; i < s.size(); i++)
        {
            if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2]))
            {
                d += (char)std::stoi(s.substr(i + 1, 2), nullptr, 16);
                i += 2;
            }
            else d += s[i];
        }
        const size_t cut = d.find_last_of("/:");
        return cut == std::string::npos || cut + 1 == d.size() ? d : d.substr(cut + 1);
    }
#endif
    return image.filename().string();
}

InstallResult RunWithProgress(const fs::path& image, const fs::path& dest, std::string& error, const InstallProgressFn& draw)
{
    InstallProgress progress;
    InstallResult result = InstallResult::Canceled;
    std::atomic<bool> done{ false };
    auto install = [&] {
        result = Install_Run(image, dest, progress, error);
        done = true;
    };
#ifdef __ANDROID__
    Gx_BigStackThread worker(install, "installation");   // 8 MiB of stack as on Linux, not the 1 MiB of Android
#else
    std::thread worker(install);
#endif
    std::string line = TRF("Installing the game data from {0}...", { DisplayName(image) });
    while (!done)
    {
        double f = progress.total ? (double)progress.done / progress.total : 0.0;
        if (!draw(line.c_str(), f)) progress.cancel = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    worker.join();
    return result;
}
}   // namespace

bool InstallUI_Run(SDL_Window* parent, const fs::path& dest, const std::string& foundImage, const std::string& damage,
                   const InstallProgressFn& draw)
{
    std::string why = damage.empty() ? TR("The game data is not installed yet.")
                                     : TRF("The installed game data is damaged ({0}). Install the game again.", { damage });
    fs::path image;
    if (!foundImage.empty() && Release_Find(Install_GameId(foundImage)))
    {
        Answer a = Ask(parent, SDL_MESSAGEBOX_INFORMATION,
                       why + " " + TRF("Install it from\n\n{0}?\n\nChoose No to select a different disc image.", { foundImage }), "yes|no|cancel");
        if (a == Answer::Cancel) return false;
        if (a == Answer::Yes) image = fs::u8path(foundImage);
    }
    else if (Ask(parent, SDL_MESSAGEBOX_INFORMATION,
                 why + "\n\n" + TR("Select your disc image of MySims Agents (USA, Europe or Japan; ISO, RVZ, WIA or WBFS). "
                                   "The installation takes about one minute and needs 2.2 GB of free space. You do not need "
                                   "the disc image after the installation."),
                 "ok|cancel") != Answer::Yes)
        return false;
    // about 2.1 GB is written: say so before starting rather than failing halfway
    {
        std::error_code ec;
        fs::path probe = dest;
        while (!probe.empty() && !fs::exists(probe, ec) && probe != probe.parent_path()) probe = probe.parent_path();
        fs::space_info sp = fs::space(probe.empty() ? fs::path(".") : probe, ec);
        constexpr uintmax_t kNeed = 2300ull << 20;
        if (!ec && sp.available < kNeed)
        {
            Ask(parent, SDL_MESSAGEBOX_ERROR,
                TRF("There is not enough free space for the game data. It needs 2.2 GB. The drive with {0} has {1} MB of "
                    "free space.\n\nMake more free space on that drive, then try again.",
                    { dest.string(), std::to_string(sp.available >> 20) }),
                "ok");
            return false;
        }
    }
    for (;;)
    {
        if (image.empty() && !PickImage(parent, image)) return false;
        LOG_INFO("installing game data from {} to {}", image.string(), dest.string());
        std::string error;
        InstallResult r = RunWithProgress(image, dest, error, draw);
        if (r == InstallResult::Ok)
        {
            LOG_INFO("game data installed");
            return true;
        }
        if (r == InstallResult::Canceled) return false;
        LOG_ERROR("install failed: {}", error);
        std::string msg = std::string(TR("Could not install the game data:")) + "\n\n" + error;
        // Android: a disc image straight from a cloud app can be a stream that cannot seek
        if (r == InstallResult::NotSeekable)
            msg = std::string(TR("Could not install the game data:")) + "\n\n" +
                  TR("This file cannot be read where it is, for example straight from a cloud app. Download it to this "
                     "device first, for example to Download, then select it there.");
        if (r == InstallResult::WriteFailed)
        {
            // usually a protected folder (Program Files, a read-only drive) or a full disk
            msg += Paths_Portable()
                       ? "\n\n" + std::string(TR("The game cannot write to its own folder (portable installation). Move the "
                                                 "MyRecompAgents folder to a folder that you own, for example Documents. Do "
                                                 "not use Program Files. Make sure that the drive has 2.2 GB of free space. "
                                                 "Then start the game again."))
                       : "\n\n" + std::string(TR("The game cannot write to its data folder. Make sure that the drive has 2.2 "
                                                 "GB of free space. Then start the game again."));
            Ask(parent, SDL_MESSAGEBOX_ERROR, msg, "ok");
            return false;
        }
        if (Ask(parent, SDL_MESSAGEBOX_ERROR, msg + "\n\n" + TR("Select a different disc image?"), "ok|cancel") != Answer::Yes) return false;
        image.clear();
    }
}
