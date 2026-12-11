#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

// Installs the game data from the user's disc image (ISO, RVZ, WIA, WBFS, CISO, GCZ, ...)
// using nod. The output is the layout DolphinTool's "extract -g" produces, which the
// runtime reads:
//   <dest>/sys/{boot.bin,bi2.bin,apploader.img,main.dol,fst.bin}
//   <dest>/files/...                      (the data partition's file system)
//   <dest>/{ticket,tmd,cert,h3}.bin
//   <dest>/disc/{header,region}.bin
//   <dest>/disc/unencrypted.bin           (first 0x50000 bytes of the disc, for raw reads)
// so the disc image is not needed afterwards. Everything is written to <dest>.partial
// first and renamed at the end; it is removed again if the install fails or is canceled.

struct InstallProgress
{
    std::atomic<uint64_t> done{ 0 };     // bytes written
    std::atomic<uint64_t> total{ 0 };    // known once the file system has been read
    std::atomic<bool> cancel{ false };
};

enum class InstallResult
{
    Ok,
    OpenFailed,       // not a readable disc image
    WrongGame,        // not one of the supported releases (R6QE69, R5XP69, R5XJ13)
    WrongVersion,     // a supported game ID, but main.dol differs from the one this build was made from
    WriteFailed,
    Canceled,
    NotSeekable,      // Android: the file can only be read from start to end (for example straight from a cloud app)
};

// Game ID of the image, or an empty string if it cannot be opened. Android: image can also be a
// content:// URI from the file dialog (also for Install_Run).
std::string Install_GameId(const std::filesystem::path& image);

// The newest disc image in dir (.iso .wbfs .rvz .wia .ciso .gcz .nfs) of a supported release, or
// an empty string. The Android launcher looks in the drop folder (Host_DropFolder).
std::string Install_FindImage(const std::filesystem::path& dir);

InstallResult Install_Run(const std::filesystem::path& image, const std::filesystem::path& dest,
                          InstallProgress& progress, std::string& error);

// File dialog filter description of the supported image types
extern const wchar_t* const kInstallImageFilter;
