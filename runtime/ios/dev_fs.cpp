// /dev/fs and NAND file access, backed by a host directory.
#include "../config.h"
#include "ios.h"
#include "../kernel/memory.h"
#include "../log.h"
#include "../kernel/host.h"
#include "../region.h"

#include "../ui/notice.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <vector>

namespace fs = std::filesystem;

static fs::path HostPath(const std::string& nandPath)
{
    std::string p = nandPath;
    while (!p.empty() && p[0] == '/') p.erase(0, 1);
    return fs::path(IOS_NandRoot()) / fs::path(std::u8string(p.begin(), p.end()));
}

static bool ValidPath(const std::string& p)
{
    return !p.empty() && p[0] == '/' && p.find("..") == std::string::npos;
}

// A host write that failed (disk full, file locked by another program, no permission):
// logged, shown on the overlay with the Windows reason, and returned to the game as a NAND
// error it reports. The SDK turns ISFS codes into NAND results (table 0x804B20D4) and the game
// picks its message in lua_GetErrorString 0x80275FF4: no space (-108 -> -9) shows NAND_05;
// busy (-118 -> -3) shows NAND_11. Access denied (-102 -> -1) would not do: the game counts
// that result as a successful save (NandFile_MapResult 0x800A0094 category 3).
static bool IsDiskFull(const std::error_code& ec)
{
    return ec == std::errc::no_space_on_device || ec.value() == 112 /*ERROR_DISK_FULL*/ || ec.value() == 39 /*ERROR_HANDLE_DISK_FULL*/;
}

static int32_t HostWriteFailed(const std::string& nandPath, const fs::path& hp, std::string why, bool full)
{
    if (full) why = "the disk is full";
    while (!why.empty() && (why.back() == '\r' || why.back() == '\n' || why.back() == ' ' || why.back() == '.')) why.pop_back();
    LOG_WARN("FS: could not save {} ({}): {}", nandPath, hp.string(), why);
    Overlay_Notice("Could not save", std::format("{}: {}", hp.filename().string(), why));
    return full ? FS_ENOSPC : FS_EBUSY;
}

// ------------------------------------------------------------------ file cache
// File opens run on the game thread while it holds interrupts, and the game opens each 4 MB
// save file up to three times in a row (save select, and now and then in play). Opening a file
// on Windows can take several ms (antivirus scans), long enough for the AI to replay a stale
// audio block. Only this process writes the NAND while the game runs, so file contents are
// kept after the first load: a flush updates its entry, and create / delete / rename clear it.
namespace
{
std::mutex s_cacheMutex;
std::map<std::string, std::vector<uint8_t>> s_cache;
}   // namespace

static void CacheClear()
{
    std::lock_guard lk(s_cacheMutex);
    s_cache.clear();
}

// ------------------------------------------------------------------ file handle
class NandFile : public IOSDevice
{
public:
    NandFile(const std::string& path, uint32_t mode) : IOSDevice(path), m_mode(mode) {}

    bool Load(int32_t* err)
    {
        fs::path hp = HostPath(m_name);
        std::error_code ec;
        if (!fs::is_regular_file(hp, ec))
        {
            *err = FS_ENOENT;
            return false;
        }
        // one bulk read: this runs on the game thread with interrupts held, so a slow
        // byte-by-byte read here stalls the audio interrupt (stale AI blocks)
        uint64_t t0 = Host_Counter();
        m_data.clear();
        bool cached = false;
        {
            std::lock_guard lk(s_cacheMutex);
            auto it = s_cache.find(m_name);
            if (it != s_cache.end()) { m_data = it->second; cached = true; }
        }
        if (!cached)
        if (FILE* f = _wfopen(hp.c_str(), L"rb"))
        {
            uintmax_t size = fs::file_size(hp, ec);
            if (!ec && size)
            {
                m_data.resize((size_t)size);
                m_data.resize(fread(m_data.data(), 1, m_data.size(), f));
            }
            fclose(f);
            std::lock_guard lk(s_cacheMutex);
            s_cache[m_name] = m_data;
        }
        static const bool trace = getenv("BKR_FS_TRACE") != nullptr;   // test aid: log every NAND file load
        if (trace)
            LOG_INFO("FS: load {} ({} bytes, {:.2f} ms{})", m_name, m_data.size(),
                     (double)(Host_Counter() - t0) * 1000.0 / Host_CounterFreq(), cached ? ", cached" : "");
        return true;
    }

    IOSReply Close() override
    {
        return { Flush() };
    }

    IOSReply Read(uint32_t addr, uint32_t size) override
    {
        if (!(m_mode & 1)) return { FS_EACCES };
        uint32_t n = (uint32_t)std::min<size_t>(size, m_data.size() > m_pos ? m_data.size() - m_pos : 0);
        memcpy(PhysPtr(addr), m_data.data() + m_pos, n);
        m_pos += n;
        return { (int32_t)n, false, 2000 + n / 4 };
    }

    IOSReply Write(uint32_t addr, uint32_t size) override
    {
        if (!(m_mode & 2)) return { FS_EACCES };
        if (m_pos + size > m_data.size()) m_data.resize(m_pos + size);
        memcpy(m_data.data() + m_pos, PhysPtr(addr), size);
        m_pos += size;
        m_dirty = true;
        return { (int32_t)size, false, 4000 + size / 2 };
    }

    IOSReply Seek(int32_t off, uint32_t whence) override
    {
        int64_t np;
        switch (whence)
        {
        case 0: np = off; break;
        case 1: np = (int64_t)m_pos + off; break;
        case 2: np = (int64_t)m_data.size() + off; break;
        default: return { FS_EINVAL };
        }
        if (np < 0 || np > (int64_t)m_data.size()) return { FS_EINVAL };
        m_pos = (size_t)np;
        return { (int32_t)m_pos };
    }

    IOSReply Ioctl(const IOSRequest& r) override
    {
        if (r.ioctl == 11)   // GetFileStats
        {
            Write32(0x80000000 | r.outAddr, (uint32_t)m_data.size());
            Write32(0x80000000 | (r.outAddr + 4), (uint32_t)m_pos);
            return { IPC_SUCCESS };
        }
        return IOSDevice::Ioctl(r);
    }

private:
    // Writes the file to the host on close. A host failure (disk full, file locked or
    // read-only) is reported to the game as a NAND error, so it shows its own "could not
    // save" message as on a Wii, and on the overlay with the Windows reason.
    int32_t Flush()
    {
        if (!m_dirty) return IPC_SUCCESS;
        m_dirty = false;
        // write-then-rename so an interrupted save never leaves a truncated file
        fs::path hp = HostPath(m_name);
        fs::path tmp = hp;
        tmp += ".tmp";
        std::error_code ec;
        if (FILE* f = _wfopen(tmp.c_str(), L"wb"))
        {
            bool ok = fwrite(m_data.data(), 1, m_data.size(), f) == m_data.size();
            int e = ok ? 0 : errno;
            if (fclose(f) != 0 && ok) { ok = false; e = errno; }
            if (!ok)
            {
                fs::remove(tmp, ec);
                return HostWriteFailed(m_name, hp, std::generic_category().message(e), e == ENOSPC);
            }
        }
        else
            return HostWriteFailed(m_name, hp, std::generic_category().message(errno), errno == ENOSPC);
        fs::rename(tmp, hp, ec);
        if (ec)
        {
            std::error_code ec2;
            fs::remove(tmp, ec2);
            CacheClear();
            return HostWriteFailed(m_name, hp, ec.message(), IsDiskFull(ec));
        }
        std::lock_guard lk(s_cacheMutex);
        s_cache[m_name] = m_data;
        return IPC_SUCCESS;
    }

    uint32_t m_mode;
    std::vector<uint8_t> m_data;
    size_t m_pos = 0;
    bool m_dirty = false;
};

std::shared_ptr<IOSDevice> MakeNandFile(const std::string& path, uint32_t mode, int32_t* err)
{
    if (!ValidPath(path)) { *err = FS_EINVAL; return nullptr; }
    auto f = std::make_shared<NandFile>(path, mode);
    if (!f->Load(err)) return nullptr;
    *err = IPC_SUCCESS;
    return f;
}

// ------------------------------------------------------------------ /dev/fs
class FSDevice : public IOSDevice
{
public:
    FSDevice() : IOSDevice("/dev/fs") {}

    IOSReply Ioctl(const IOSRequest& r) override
    {
        uint32_t in = 0x80000000 | r.inAddr;
        uint32_t out = 0x80000000 | r.outAddr;
        LOG_DEBUG("FS ioctl {:x} in {:x}+{:x} out {:x}+{:x}", r.ioctl, r.inAddr, r.inSize, r.outAddr, r.outSize);
        switch (r.ioctl)
        {
        case 0x02:   // GetStats
        {
            memset(PhysPtr(r.outAddr), 0, r.outSize);
            if (r.outSize >= 0x1C)
            {
                Write32(out + 0x00, 0x4000);   // cluster size
                Write32(out + 0x04, 0x5DEC);   // free clusters
                Write32(out + 0x08, 0x1DD4);   // used clusters
                Write32(out + 0x0C, 0x10);
                Write32(out + 0x10, 0x10);
                Write32(out + 0x14, 0x146B);   // free inodes
                Write32(out + 0x18, 0x0394);   // used inodes
            }
            return { IPC_SUCCESS };
        }
        case 0x03:   // CreateDir
        case 0x09:   // CreateFile
        {
            std::string path = ReadGuestString(r.inAddr + 6);
            if (!ValidPath(path)) return { FS_EINVAL };
            fs::path hp = HostPath(path);
            std::error_code ec;
            if (fs::exists(hp, ec)) return { FS_EEXIST };
            if (!fs::exists(hp.parent_path(), ec)) return { FS_ENOENT };
            CacheClear();
            if (r.ioctl == 0x03)
                fs::create_directory(hp, ec);
            else if (FILE* f = _wfopen(hp.c_str(), L"wb"))
                fclose(f);
            else
                ec = std::error_code(errno, std::generic_category());
            if (ec) return { HostWriteFailed(path, hp, ec.message(), IsDiskFull(ec) || ec.value() == ENOSPC) };
            LOG_INFO("FS: create {} {}", r.ioctl == 3 ? "dir" : "file", path);
            return { IPC_SUCCESS };
        }
        case 0x05:   // SetAttr
            return { IPC_SUCCESS };
        case 0x06:   // GetAttr
        {
            std::string path = ReadGuestString(r.inAddr);
            if (!ValidPath(path)) return { FS_EINVAL };
            std::error_code ec;
            if (!fs::exists(HostPath(path), ec)) return { FS_ENOENT };
            if (r.outSize >= 0x4C)
            {
                memset(PhysPtr(r.outAddr), 0, 0x4C);
                Write32(out, 0x1000);                 // owner uid
                Write16(out + 4, 0x3031);             // gid ("01")
                strncpy_s((char*)PhysPtr(r.outAddr + 6), 64, path.c_str(), 63);
                Write8(out + 0x46, 3);                // owner rw
                Write8(out + 0x47, 3);                // group rw
                Write8(out + 0x48, 3);                // other rw
                Write8(out + 0x49, 0);
            }
            return { IPC_SUCCESS };
        }
        case 0x07:   // Delete
        {
            std::string path = ReadGuestString(r.inAddr);
            if (!ValidPath(path)) return { FS_EINVAL };
            std::error_code ec;
            fs::path hp = HostPath(path);
            if (!fs::exists(hp, ec)) return { FS_ENOENT };
            CacheClear();
            fs::remove_all(hp, ec);
            LOG_INFO("FS: delete {}", path);
            return { IPC_SUCCESS };
        }
        case 0x08:   // Rename
        {
            std::string from = ReadGuestString(r.inAddr);
            std::string to = ReadGuestString(r.inAddr + 64);
            if (!ValidPath(from) || !ValidPath(to)) return { FS_EINVAL };
            std::error_code ec;
            fs::path a = HostPath(from), b = HostPath(to);
            if (!fs::exists(a, ec)) return { FS_ENOENT };
            // a file replaces the target in one step (the old save survives a failure);
            // a directory has to remove the old one first
            // test aid: BKR_TEST_SAVE_FAIL=full|locked fails every rename (the save commit)
            static const char* testFail = getenv("BKR_TEST_SAVE_FAIL");
            if (testFail)
                return { HostWriteFailed(to, b, std::string(testFail) == "full" ? "" : "test: the file is locked", std::string(testFail) == "full") };
            CacheClear();
            if (fs::is_directory(a, ec) && fs::exists(b, ec)) fs::remove_all(b, ec);
            fs::rename(a, b, ec);
            if (ec) return { HostWriteFailed(to, b, ec.message(), IsDiskFull(ec)) };
            LOG_INFO("FS: rename {} -> {}", from, to);
            return { IPC_SUCCESS };
        }
        case 0x0A:   // SetFileVersionControl
            return { IPC_SUCCESS };
        case 0x0D:   // Shutdown
            return { IPC_SUCCESS };
        default:
            return IOSDevice::Ioctl(r);
        }
    }

    IOSReply Ioctlv(const IOSRequest& r) override
    {
        LOG_DEBUG("FS ioctlv {:x} ({} in, {} io){}", r.ioctl, r.in.size(), r.io.size(),
                  r.in.empty() ? "" : " " + ReadGuestString(r.in[0].addr));
        switch (r.ioctl)
        {
        case 0x04:   // ReadDir
        {
            if (r.in.empty()) return { FS_EINVAL };
            std::string path = ReadGuestString(r.in[0].addr);
            if (!ValidPath(path)) return { FS_EINVAL };
            fs::path hp = HostPath(path);
            std::error_code ec;
            // a file is not a directory, but it exists: games (Castaway) read the directory of
            // a save file to see whether it is there
            if (!fs::is_directory(hp, ec)) return { fs::exists(hp, ec) ? FS_EINVAL : FS_ENOENT };
            std::vector<std::string> names;
            for (auto& e : fs::directory_iterator(hp, ec))
                names.push_back(e.path().filename().string());
            if (r.in.size() == 1 && r.io.size() == 1)
            {
                Write32(0x80000000 | r.io[0].addr, (uint32_t)names.size());
                return { IPC_SUCCESS };
            }
            uint32_t maxEntries = Read32(0x80000000 | r.in[1].addr);
            uint8_t* o = PhysPtr(r.io[0].addr);
            memset(o, 0, r.io[0].size);
            uint32_t n = 0;
            size_t pos = 0;
            for (auto& nm : names)
            {
                if (n >= maxEntries) break;
                if (pos + nm.size() + 1 > r.io[0].size) break;
                memcpy(o + pos, nm.c_str(), nm.size() + 1);
                pos += nm.size() + 1;
                n++;
            }
            Write32(0x80000000 | r.io[1].addr, n);
            return { IPC_SUCCESS };
        }
        case 0x0C:   // GetUsage
        {
            if (r.io.size() >= 2)
            {
                Write32(0x80000000 | r.io[0].addr, 4);   // clusters
                Write32(0x80000000 | r.io[1].addr, 4);   // inodes
            }
            return { IPC_SUCCESS };
        }
        default:
            return IOSDevice::Ioctlv(r);
        }
    }
};

std::shared_ptr<IOSDevice> MakeFSDevice() { return std::make_shared<FSDevice>(); }

// ------------------------------------------------------------------ system files
struct SCEntry { uint8_t type; std::string name; std::vector<uint8_t> data; };

static std::vector<uint8_t> BuildSysconf()
{
    std::vector<SCEntry> e;
    e.push_back({ 1, "BT.DINF", std::vector<uint8_t>(0x460 + 1) });
    e.push_back({ 1, "BT.CDIF", std::vector<uint8_t>(0x204 + 1) });
    e.push_back({ 5, "BT.SENS", { 0, 0, 0, 3 } });
    e.push_back({ 3, "BT.BAR", { 1 } });
    e.push_back({ 3, "BT.SPKV", { 0x58 } });
    e.push_back({ 3, "BT.MOT", { 1 } });
    std::vector<uint8_t> nick = { 0, 'R', 0, 'e', 0, 'c', 0, 'o', 0, 'm', 0, 'p' };
    nick.resize(22);
    nick[21] = 6;
    e.push_back({ 2, "IPL.NIK", nick });
    e.push_back({ 3, "IPL.LNG", { (uint8_t)Region_SystemLanguage() } });
    std::vector<uint8_t> sadr(0x1007 + 1);
    sadr[0] = Region_Current().country;   // a country of the release's region
    e.push_back({ 1, "IPL.SADR", sadr });
    std::vector<uint8_t> pc(0x49 + 1);
    pc[1] = 0x04; pc[2] = 0x14;
    e.push_back({ 2, "IPL.PC", pc });
    e.push_back({ 5, "IPL.CB", { 0, 0, 0, 0 } });
    e.push_back({ 3, "IPL.AR", { (uint8_t)(g_config.widescreen ? 1 : 0) } });
    e.push_back({ 3, "IPL.SSV", { 1 } });
    e.push_back({ 3, "IPL.SND", { 1 } });   // sound: stereo
    e.push_back({ 7, "IPL.CD", { 0 } });
    e.push_back({ 7, "IPL.CD2", { 0 } });
    e.push_back({ 7, "IPL.EULA", { 1 } });
    e.push_back({ 3, "IPL.UPT", { 2 } });
    // progressive scan and EuRGB60 (60 Hz on a PAL Wii); both off for PAL mode, where the
    // European game picks its 50 Hz interlaced mode
    const bool pal50 = Region_Pal50();
    e.push_back({ 3, "IPL.PGS", { (uint8_t)(pal50 ? 0 : 1) } });
    e.push_back({ 3, "IPL.E60", { (uint8_t)(pal50 ? 0 : 1) } });
    e.push_back({ 3, "IPL.DH", { 0 } });
    e.push_back({ 5, "IPL.INC", { 0, 0, 0, 8 } });
    e.push_back({ 5, "IPL.FRC", { 0, 0, 0, 0x28 } });
    e.push_back({ 2, "IPL.IDL", { 0, 1 } });
    e.push_back({ 5, "NET.WCFG", { 0, 0, 0, 1 } });
    e.push_back({ 5, "NET.CTPC", std::vector<uint8_t>(4) });
    e.push_back({ 3, "WWW.RST", { 0 } });
    e.push_back({ 7, "MPLS.MOVIE", { 1 } });

    std::vector<uint8_t> buf = { 'S', 'C', 'v', '0' };
    auto put16 = [](std::vector<uint8_t>& b, uint16_t v) { b.push_back(v >> 8); b.push_back((uint8_t)v); };
    put16(buf, (uint16_t)e.size());
    size_t entriesBegin = buf.size() + 2 * (e.size() + 1);
    std::vector<uint8_t> ent;
    for (auto& it : e)
    {
        put16(buf, (uint16_t)(entriesBegin + ent.size()));
        ent.push_back((uint8_t)((it.type << 5) | (it.name.size() - 1)));
        ent.insert(ent.end(), it.name.begin(), it.name.end());
        if (it.type == 1) put16(ent, (uint16_t)(it.data.size() - 1));
        else if (it.type == 2) ent.push_back((uint8_t)(it.data.size() - 1));
        ent.insert(ent.end(), it.data.begin(), it.data.end());
    }
    put16(buf, (uint16_t)(entriesBegin + ent.size()));
    buf.insert(buf.end(), ent.begin(), ent.end());
    buf.resize(0x4000);
    memcpy(buf.data() + 0x4000 - 4, "SCed", 4);
    return buf;
}

std::vector<uint8_t> BuildSettingTxt()
{
    std::vector<uint8_t> out(0x100, 0);
    uint32_t key = 0x73B5DBFA;
    size_t pos = 0;
    auto line = [&](const std::string& s) {
        for (char c : s)
        {
            if (pos >= out.size()) return;
            out[pos++] = (uint8_t)(c ^ (key & 0xFF));
            key = (key >> 31) | (key << 1);
        }
    };
    // a console of the release's region
    const GameRelease& r = Region_Current();
    line(std::string("AREA=") + r.area + "\r\n");
    line(std::string("MODEL=") + r.model + "\r\n");
    line("DVD=0\r\n");
    line("MPCH=0x7FFE\r\n");
    line(std::string("CODE=") + r.code + "\r\n");
    line("SERNO=123456789\r\n");
    line(std::string("VIDEO=") + r.video + "\r\n");
    line(std::string("GAME=") + r.game + "\r\n");
    return out;
}

void NAND_InitSystemFiles()
{
    std::error_code ec;
    fs::create_directories(HostPath("/shared2/sys"), ec);
    fs::create_directories(HostPath(Region_TitleDataDir()), ec);
    fs::create_directories(HostPath("/title/00000001/00000002/data"), ec);
    fs::create_directories(HostPath("/tmp"), ec);
    fs::create_directories(HostPath("/meta"), ec);
    fs::create_directories(HostPath("/sys"), ec);
    fs::path sc = HostPath("/shared2/sys/SYSCONF");
    {
        // regenerated every boot so config.ini changes (language, aspect) apply
        auto b = BuildSysconf();
        std::ofstream(sc, std::ios::binary).write((const char*)b.data(), b.size());
    }
    fs::path st = HostPath("/title/00000001/00000002/data/setting.txt");
    {
        // also every boot: it names the console's region, and the NAND is shared by the
        // releases (installing the European disc after the USA one must not keep a US console)
        fs::create_directories(st.parent_path(), ec);
        auto b = BuildSettingTxt();
        std::ofstream(st, std::ios::binary).write((const char*)b.data(), b.size());
    }
    // the save files go into the file cache now, before the game runs, so the save-select
    // screen never waits on Windows to open them (see the file cache above)
    std::string dataDir = Region_TitleDataDir();
    size_t total = 0;
    for (auto& e : fs::directory_iterator(HostPath(dataDir), ec))
    {
        if (!e.is_regular_file(ec)) continue;
        uintmax_t size = e.file_size(ec);
        if (ec || size > 64u << 20) continue;
        std::vector<uint8_t> d((size_t)size);
        if (FILE* f = _wfopen(e.path().c_str(), L"rb"))
        {
            d.resize(fread(d.data(), 1, d.size(), f));
            fclose(f);
            total += d.size();
            std::lock_guard lk(s_cacheMutex);
            s_cache[dataDir + "/" + e.path().filename().string()] = std::move(d);
        }
    }
    LOG_INFO("FS: {} KB of save data cached", total / 1024);
}
