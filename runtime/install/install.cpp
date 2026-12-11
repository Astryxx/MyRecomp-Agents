#include "install.h"
#include "../kernel/host.h"
#include "../kernel/sha1.h"
#include "releases.h"

#include <nod.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#ifdef __ANDROID__
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <mutex>
#endif

namespace fs = std::filesystem;

const wchar_t* const kInstallImageFilter = L"*.iso;*.rvz;*.wia;*.wbfs;*.ciso;*.gcz;*.nfs";

namespace
{
constexpr uint64_t kUnencryptedSize = 0x50000;

struct NodDeleter { void operator()(NodHandle* h) const { nod_free(h); } };
using NodPtr = std::unique_ptr<NodHandle, NodDeleter>;

std::string NodError()
{
    const char* m = nod_error_message();
    return m ? m : "unknown error";
}

#ifdef __ANDROID__
// A content:// URI from Android's file dialog. SDL opens it through Java (ContentResolver), and
// nod reads it through these callbacks. nod can read from more than one thread, so the seek and
// the read are one step under a lock.
struct UriStream
{
    SDL_IOStream* io;
    std::mutex lock;
};

int64_t UriReadAt(void* user, uint64_t offset, void* out, size_t len)
{
    auto* s = (UriStream*)user;
    std::lock_guard g(s->lock);
    if (offset > (uint64_t)INT64_MAX || SDL_SeekIO(s->io, (Sint64)offset, SDL_IO_SEEK_SET) < 0) return -1;
    size_t total = 0;
    while (total < len)
    {
        const size_t n = SDL_ReadIO(s->io, (uint8_t*)out + total, len - total);
        if (n == 0) break;   // the end of the file, or an error
        total += n;
    }
    if (total == 0 && SDL_GetIOStatus(s->io) == SDL_IO_STATUS_ERROR) return -1;
    return (int64_t)total;
}

int64_t UriLength(void* user)
{
    auto* s = (UriStream*)user;
    std::lock_guard g(s->lock);
    const Sint64 n = SDL_GetIOSize(s->io);
    return n < 0 ? -1 : (int64_t)n;
}

// nod calls this when it frees the disc handle, and also when nod_disc_open_stream fails
void UriClose(void* user)
{
    auto* s = (UriStream*)user;
    SDL_CloseIO(s->io);
    delete s;
}
#endif

// notSeekable (Android): set when the file can only be read from start to end
NodPtr OpenDisc(const fs::path& image, std::string& error, bool* notSeekable = nullptr)
{
    NodDiscOptions opt{};
    opt.preloader_threads = 1;   // read ahead while files are written
    NodHandle* h = nullptr;
    const std::string name = (const char*)image.u8string().c_str();
#ifdef __ANDROID__
    if (name.starts_with("content://"))
    {
        SDL_IOStream* io = SDL_IOFromFile(name.c_str(), "rb");
        if (!io)
        {
            error = std::string("cannot open the file (") + SDL_GetError() + ")";
            return nullptr;
        }
        // Some cloud apps give a stream (a pipe) instead of the file: nod needs to seek, and a
        // stream has no size and cannot seek
        if (SDL_GetIOSize(io) < 0 || SDL_SeekIO(io, 0, SDL_IO_SEEK_SET) < 0)
        {
            error = std::string("the file cannot seek (") + SDL_GetError() + ")";
            SDL_CloseIO(io);
            if (notSeekable) *notSeekable = true;
            return nullptr;
        }
        const NodDiscStream stream{ .user_data = new UriStream{ io, {} }, .read_at = UriReadAt, .stream_len = UriLength, .close = UriClose };
        if (nod_disc_open_stream(&stream, &opt, &h) != NOD_RESULT_OK)
        {
            error = NodError();
            return nullptr;
        }
        return NodPtr(h);
    }
#endif
    if (nod_disc_open(name.c_str(), &opt, &h) != NOD_RESULT_OK)
    {
        error = NodError();
        return nullptr;
    }
    return NodPtr(h);
}

bool ReadExact(NodHandle* h, uint8_t* out, size_t len)
{
    while (len)
    {
        int64_t n = nod_read(h, out, len);
        if (n <= 0) return false;
        out += n;
        len -= (size_t)n;
    }
    return true;
}

bool WriteFile(const fs::path& p, const void* data, size_t len)
{
    FILE* f = Host_Open(p.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

struct FstEntry
{
    uint32_t index;
    bool dir;
    uint32_t size;   // file size, or the end index for directories
    std::string name;
};

uint32_t CollectFst(uint32_t index, NodNodeKind kind, const char* name, uint32_t size, void* user)
{
    ((std::vector<FstEntry>*)user)->push_back({ index, kind == NOD_NODE_KIND_DIRECTORY, size, name });
    return index + 1;
}
}   // namespace

std::string Install_GameId(const fs::path& image)
{
    std::string error;
    NodPtr disc = OpenDisc(image, error);
    NodDiscHeader h{};
    if (!disc || nod_disc_header(disc.get(), &h) != NOD_RESULT_OK) return {};
    return std::string(h.game_id, 6);
}

std::string Install_FindImage(const fs::path& dir)
{
    if (dir.empty()) return {};
    constexpr const char* kExts[] = { ".iso", ".wbfs", ".rvz", ".wia", ".ciso", ".gcz", ".nfs" };
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        std::string ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return (char)tolower((unsigned char)c); });
        std::error_code ec2;
        if (std::find(std::begin(kExts), std::end(kExts), ext) != std::end(kExts) && it->is_regular_file(ec2))
            found.push_back({ it->last_write_time(ec2), it->path() });
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });   // newest first
    for (const auto& [time, path] : found)
        if (Release_Find(Install_GameId(path))) return (const char*)path.u8string().c_str();
    return {};
}

InstallResult Install_Run(const fs::path& image, const fs::path& dest, InstallProgress& progress, std::string& error)
{
    bool notSeekable = false;
    NodPtr disc = OpenDisc(image, error, &notSeekable);
    if (!disc) return notSeekable ? InstallResult::NotSeekable : InstallResult::OpenFailed;
    NodDiscHeader header{};
    if (nod_disc_header(disc.get(), &header) != NOD_RESULT_OK)
    {
        error = NodError();
        return InstallResult::OpenFailed;
    }
    const GameRelease* rel = Release_Find(std::string(header.game_id, 6));
    if (!rel)
    {
        error = "the disc is " + std::string(header.game_id, 6) + ", not MySims Agents (" + kReleaseNames + ")";
        return InstallResult::WrongGame;
    }

    // unencrypted area (disc header, partition table, region info) for raw disc reads
    std::vector<uint8_t> raw(kUnencryptedSize);
    if (nod_seek(disc.get(), 0, 0) != 0 || !ReadExact(disc.get(), raw.data(), raw.size()))
    {
        error = "cannot read the disc header: " + NodError();
        return InstallResult::OpenFailed;
    }

    NodHandle* partRaw = nullptr;
    if (nod_disc_open_partition_kind(disc.get(), NOD_PARTITION_KIND_DATA, nullptr, &partRaw) != NOD_RESULT_OK)
    {
        error = "cannot open the data partition: " + NodError();
        return InstallResult::OpenFailed;
    }
    NodPtr part(partRaw);
    NodPartitionMeta meta{};
    if (nod_partition_meta(part.get(), &meta) != NOD_RESULT_OK || !meta.raw_dol.data)
    {
        error = "cannot read the partition headers: " + NodError();
        return InstallResult::OpenFailed;
    }
    // the recompiled code is generated from exactly this main.dol
    uint8_t sha[20];
    char hex[41] = {};
    const KnownFile* dol = nullptr;
    for (auto& k : std::span(rel->files, rel->fileCount))
        if (strcmp(k.path, "sys/main.dol") == 0) dol = &k;
    Sha1::Hash(meta.raw_dol.data, meta.raw_dol.size, sha);
    for (int i = 0; i < 20; i++) snprintf(hex + 2 * i, 3, "%02x", sha[i]);
    if (!dol || strcmp(hex, dol->sha1) != 0)
    {
        error = std::string("this version of the game is not supported (main.dol differs from the ") + rel->name +
                " release this build is made for)";
        return InstallResult::WrongVersion;
    }

    std::vector<FstEntry> fst;
    nod_partition_iterate_fst(part.get(), CollectFst, &fst);
    uint64_t total = 0;
    for (auto& e : fst)
        if (!e.dir) total += e.size;
    progress.total = total;
    progress.done = 0;

    fs::path tmp = dest;
    tmp += ".partial";
    std::error_code ec;
    fs::remove_all(tmp, ec);   // the remaining files of an interrupted installation
    // removes the partial output on failure or cancel (after the final rename it is gone)
    struct PartialGuard
    {
        fs::path p;
        ~PartialGuard() { std::error_code e; fs::remove_all(p, e); }
    } guard{ tmp };
    fs::create_directories(tmp / "sys", ec);
    fs::create_directories(tmp / "disc", ec);
    fs::create_directories(tmp / "files", ec);
    if (ec)
    {
        error = "cannot create " + tmp.string() + ": " + ec.message();
        return InstallResult::WriteFailed;
    }

    struct Blob { const char* path; NodBlob blob; };
    const Blob blobs[] = {
        { "sys/boot.bin", meta.raw_boot },       { "sys/bi2.bin", meta.raw_bi2 },
        { "sys/apploader.img", meta.raw_apploader }, { "sys/main.dol", meta.raw_dol },
        { "sys/fst.bin", meta.raw_fst },         { "ticket.bin", meta.raw_ticket },
        { "tmd.bin", meta.raw_tmd },             { "cert.bin", meta.raw_cert_chain },
        { "h3.bin", meta.raw_h3_table },
    };
    bool ok = true;
    for (auto& b : blobs)
        if (b.blob.data) ok &= WriteFile(tmp / b.path, b.blob.data, b.blob.size);
    ok &= WriteFile(tmp / "disc/header.bin", raw.data(), 0x100);
    ok &= WriteFile(tmp / "disc/region.bin", raw.data() + 0x4E000, 0x20);
    ok &= WriteFile(tmp / "disc/unencrypted.bin", raw.data(), raw.size());
    if (!ok)
    {
        error = "cannot write to " + tmp.string();
        return InstallResult::WriteFailed;
    }

    // files/: directories carry the index one past their last child
    std::vector<std::pair<uint32_t, fs::path>> dirs = { { UINT32_MAX, tmp / "files" } };
    std::vector<uint8_t> buf(1 << 20);
    for (auto& e : fst)
    {
        while (dirs.size() > 1 && e.index >= dirs.back().first) dirs.pop_back();
        fs::path p = dirs.back().second / fs::path(std::u8string(e.name.begin(), e.name.end()));
        if (e.dir)
        {
            fs::create_directories(p, ec);
            dirs.push_back({ e.size, p });
            continue;
        }
        if (progress.cancel) return InstallResult::Canceled;
        NodHandle* fileRaw = nullptr;
        if (nod_partition_open_file(part.get(), e.index, &fileRaw) != NOD_RESULT_OK)
        {
            error = "cannot read " + e.name + ": " + NodError();
            return InstallResult::OpenFailed;
        }
        NodPtr file(fileRaw);
        FILE* out = Host_Open(p.c_str(), "wb");
        if (!out)
        {
            error = "cannot write " + p.string();
            return InstallResult::WriteFailed;
        }
        uint64_t left = e.size;
        while (left)
        {
            size_t n = (size_t)std::min<uint64_t>(left, buf.size());
            if (!ReadExact(file.get(), buf.data(), n))
            {
                fclose(out);
                error = "cannot read " + e.name + ": " + NodError();
                return InstallResult::OpenFailed;
            }
            if (fwrite(buf.data(), 1, n, out) != n)
            {
                fclose(out);
                error = "cannot write " + p.string() + " (disk full?)";
                return InstallResult::WriteFailed;
            }
            left -= n;
            progress.done += n;
            if (progress.cancel)
            {
                fclose(out);
                return InstallResult::Canceled;
            }
        }
        if (fclose(out) != 0)
        {
            error = "cannot write " + p.string() + " (disk full?)";
            return InstallResult::WriteFailed;
        }
    }

    fs::create_directories(dest.parent_path(), ec);
    // reinstall over an earlier (e.g. damaged) install: swap it out only once the new
    // copy is complete
    fs::path old = dest;
    old += ".old";
    bool replaced = false;
    if (fs::exists(dest, ec))
    {
        fs::remove_all(old, ec);
        fs::rename(dest, old, ec);
        if (ec)
        {
            error = "cannot replace " + dest.string() + ": " + ec.message();
            return InstallResult::WriteFailed;
        }
        replaced = true;
    }
    fs::rename(tmp, dest, ec);
    if (ec)
    {
        error = "cannot rename " + tmp.string() + " to " + dest.string() + ": " + ec.message();
        if (replaced) { std::error_code e2; fs::rename(old, dest, e2); }
        return InstallResult::WriteFailed;
    }
    if (replaced) fs::remove_all(old, ec);
    return InstallResult::Ok;
}
