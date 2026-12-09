// Real Wii Remote driver (see wiimote_real.h).
//
// Protocol (wiibrew "Wiimote"): HID output reports start with a report ID; byte 1 bit 0 of
// every output report is the rumble motor.
//   0x11 LEDs (bits 4-7)          0x12 reporting mode (byte1 bit 2 = continuous, byte2 = mode)
//   0x13 / 0x1A IR camera clock / logic (bit 2 = on)   0x15 status request
//   0x16 write memory (byte1 bit 2 = registers, 3 address bytes, size, 16 data bytes)
//   0x17 read memory (byte1 bit 2 = registers, 3 address bytes, 2 size bytes)
// Input reports: 0x20 status (buttons, flags: bit 1 extension, battery), 0x21 memory data,
// 0x22 acknowledgement, 0x37 data: buttons (2), accelerometer (3), basic IR (10, two dots per
// 5 bytes), extension (6). A status report (on extension changes) stops data reporting, so
// the reporting mode is set again after each one.
//
// Windows: reads go through SDL's hidapi; writes use WriteFile on our own handle and fall back
// to HidD_SetOutputReport, since the Bluetooth stacks and remote models differ in which works
// (Dolphin does the same).
//
// Test aids: BKR_FAKE_WIIMOTE=<script> replaces the hardware with a simulated remote (with a
// Nunchuk) that answers like a real one and follows a field-timed script (FakeTransport; it
// also works in scripted runs); BKR_WIIMOTE_TRACE=1 logs the state twice a second.
#include "wiimote_real.h"
#include "input.h"
#include "../config.h"
#include "../log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#pragma comment(lib, "hid.lib")
#endif

namespace
{
constexpr uint16_t kNintendo = 0x057E;
constexpr uint16_t kRemotePids[] = { 0x0306, 0x0330 };   // RVL-CNT-01, RVL-CNT-01-TR
constexpr int kReportSize = 22;

uint64_t NowMs()
{
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------- transports
struct Transport
{
    virtual ~Transport() = default;
    // false when the device is gone
    virtual bool Write(const uint8_t* data, int size) = 0;
    // bytes read, 0 on timeout, -1 when the device is gone
    virtual int Read(uint8_t* data, int size, int timeoutMs) = 0;
    virtual std::string Name() const = 0;
};

class HidTransport : public Transport
{
public:
    HidTransport(SDL_hid_device* dev, std::string path, std::string name) : m_dev(dev), m_path(std::move(path)), m_name(std::move(name))
    {
#ifdef _WIN32
        m_write = CreateFileA(m_path.c_str(), GENERIC_WRITE | GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        // Windows wants whole output reports, of the length the device declares
        PHIDP_PREPARSED_DATA pp = nullptr;
        if (m_write != INVALID_HANDLE_VALUE && HidD_GetPreparsedData(m_write, &pp))
        {
            HIDP_CAPS caps{};
            if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS && caps.OutputReportByteLength >= 2 && caps.OutputReportByteLength <= 64)
                m_reportSize = caps.OutputReportByteLength;
            HidD_FreePreparsedData(pp);
        }
#endif
    }
    ~HidTransport() override
    {
#ifdef _WIN32
        if (m_write != INVALID_HANDLE_VALUE) CloseHandle(m_write);
#endif
        SDL_hid_close(m_dev);
    }
    bool Write(const uint8_t* data, int size) override
    {
        uint8_t buf[64] = {};
        memcpy(buf, data, std::min(size, m_reportSize));
#ifdef _WIN32
        if (m_write != INVALID_HANDLE_VALUE)
        {
            // the method that worked last first
            for (int attempt = 0; attempt < 2; attempt++)
            {
                bool useSet = (attempt == 0) == m_useSetOutputReport;
                bool ok;
                if (useSet)
                    ok = HidD_SetOutputReport(m_write, buf, (ULONG)m_reportSize) != FALSE;
                else
                {
                    DWORD written = 0;
                    ok = WriteFile(m_write, buf, (DWORD)m_reportSize, &written, nullptr) && written > 0;
                }
                if (ok)
                {
                    if (useSet != m_useSetOutputReport)
                        LOG_INFO("Wii Remote: writes use {}", useSet ? "HidD_SetOutputReport" : "WriteFile");
                    m_useSetOutputReport = useSet;
                    return true;
                }
            }
            return false;
        }
#endif
        return SDL_hid_write(m_dev, buf, (size_t)m_reportSize) >= 0;
    }
    int Read(uint8_t* data, int size, int timeoutMs) override { return SDL_hid_read_timeout(m_dev, data, (size_t)size, timeoutMs); }
    std::string Name() const override { return m_name; }

private:
    SDL_hid_device* m_dev;
    std::string m_path, m_name;
    int m_reportSize = kReportSize;
#ifdef _WIN32
    HANDLE m_write = INVALID_HANDLE_VALUE;
    bool m_useSetOutputReport = false;
#endif
};

// A simulated remote with a Nunchuk (BKR_FAKE_WIIMOTE=<script file>, or 1 for no script):
// keeps its own registers and EEPROM, answers status, memory reads and writes as the hardware
// does, and sends report 0x37 every 10 ms while continuous reporting is on. Its data stays
// raw until the driver has set the camera and the Nunchuk up as a real one needs. The script
// is timed in video fields, as the game's test scripts (Input_Field), one event per line:
//   <field> point <x> <y>     aim at KPAD pos x, y (-1..1); the camera sees the sensor bar
//                             above the screen, as motion.cpp's dots
//   <field> nopoint           aim away (no dots)
//   <field> press <button> / release <button>   A B 1 2 PLUS MINUS HOME UP DOWN LEFT RIGHT Z C
//   <field> stick <x> <y>     the Nunchuk stick, -1..1
//   <field> shake on|off      shake the remote (+-2.5 g on x, 10 strokes a second)
//   <field> unplug / plug     take the Nunchuk off / put it back (status reports, as hardware)
class FakeTransport : public Transport
{
public:
    FakeTransport()
    {
        // EEPROM calibration at 0x16: zero 0x200 (x, y, z), 1 g = zero + 0x68 on each axis
        uint8_t cal[10] = { 0x80, 0x80, 0x80, 0x00, 0x9A, 0x9A, 0x9A, 0x00, 0x40, 0x00 };
        memcpy(m_eeprom + 0x16, cal, 10);
        // Nunchuk registers: ID at 0xFA, calibration at 0x20 (accelerometer zero 0x200, 1 g =
        // zero + 0xCC; stick centre 128, range 30..226)
        uint8_t id[6] = { 0x00, 0x00, 0xA4, 0x20, 0x00, 0x00 };
        memcpy(m_ext + 0xFA, id, 6);
        uint8_t ncal[16] = { 0x80, 0x80, 0x80, 0x00, 0xB3, 0xB3, 0xB3, 0x00, 0xE2, 0x1E, 0x80, 0xE2, 0x1E, 0x80, 0, 0 };
        memcpy(m_ext + 0x20, ncal, 16);
        LoadScript(getenv("BKR_FAKE_WIIMOTE"));
        Queue(Status());   // as if the remote was just connected and said hello
    }
    bool Write(const uint8_t* d, int size) override
    {
        if (size < 2) return true;
        m_rumble = d[1] & 1;
        switch (d[0])
        {
        case 0x10:
            if (m_rumble != m_loggedRumble) LOG_INFO("simulated Wii Remote: rumble {}", m_rumble ? "on" : "off");
            m_loggedRumble = m_rumble;
            break;
        case 0x11: m_leds = d[1] >> 4; break;
        case 0x12: m_continuous = (d[1] & 4) != 0; m_mode = d[2]; break;
        case 0x13: m_irClock = (d[1] & 4) != 0; break;
        case 0x1A: m_irLogic = (d[1] & 4) != 0; break;
        case 0x15: Queue(Status()); break;
        case 0x16:
        {
            uint32_t addr = (d[2] << 16) | (d[3] << 8) | d[4];
            int n = std::min<int>(d[5], 16);
            uint8_t* mem = Space(d[1] & 4, addr);
            if (mem && (m_nunchuk || (addr & 0xFFFF00) != 0xA40000)) memcpy(mem, d + 6, n);
            if ((d[1] & 4) && addr == 0xA400F0 && d[6] == 0x55) m_extInit = m_nunchuk;
            Queue({ 0x22, 0, 0, 0x16, (uint8_t)(mem ? 0 : 7) });
            break;
        }
        case 0x17:
        {
            uint32_t addr = (d[2] << 16) | (d[3] << 8) | d[4];
            int n = (d[5] << 8) | d[6];
            for (int off = 0; off < n; off += 16)
            {
                int chunk = std::min(16, n - off);
                std::vector<uint8_t> r(22, 0);
                r[0] = 0x21;
                uint8_t* mem = Space(d[1] & 4, addr + off);
                bool ok = mem && (m_nunchuk || ((addr & 0xFFFF00) != 0xA40000));
                r[3] = (uint8_t)(((chunk - 1) << 4) | (ok ? 0 : 7));
                r[4] = (uint8_t)((addr + off) >> 8);
                r[5] = (uint8_t)(addr + off);
                if (ok) memcpy(&r[6], mem, chunk);
                Queue(r);
            }
            break;
        }
        }
        return true;
    }
    int Read(uint8_t* d, int size, int timeoutMs) override
    {
        RunScript();
        if (m_queue.empty())
        {
            uint64_t now = NowMs();
            if (m_continuous && m_mode == 0x37 && now - m_lastData >= 10)
            {
                m_lastData = now;
                Queue(Data());
            }
            else
            {
                SDL_Delay((Uint32)std::min(timeoutMs, 2));
                return 0;
            }
        }
        auto r = m_queue.front();
        m_queue.pop_front();
        int n = std::min<int>(size, (int)r.size());
        memcpy(d, r.data(), n);
        return n;
    }
    std::string Name() const override { return "simulated Wii Remote"; }

private:
    struct Event { uint32_t field; std::string what; float x, y; };

    void LoadScript(const char* path)
    {
        if (!path || !strcmp(path, "1")) return;
        FILE* f = fopen(path, "r");
        if (!f) { LOG_WARN("simulated Wii Remote: no script {}", path); return; }
        char line[256];
        while (fgets(line, sizeof(line), f))
        {
            Event e{};
            char what[32] = {}, arg[32] = {};
            if (sscanf(line, "%u %31s %31s", &e.field, what, arg) < 2) continue;
            e.what = what;
            if (e.what == "point" || e.what == "stick") sscanf(line, "%*u %*s %f %f", &e.x, &e.y);
            else if (arg[0]) e.what += std::string(" ") + arg;
            m_script.push_back(e);
        }
        fclose(f);
        std::stable_sort(m_script.begin(), m_script.end(), [](const Event& a, const Event& b) { return a.field < b.field; });
        LOG_INFO("simulated Wii Remote: {} script events from {}", m_script.size(), path);
    }
    void RunScript()
    {
        static const struct { const char* name; uint16_t bit; } kButtons[] = {
            { "A", 0x0800 }, { "B", 0x0400 }, { "1", 0x0200 }, { "2", 0x0100 }, { "PLUS", 0x0010 }, { "MINUS", 0x1000 },
            { "HOME", 0x8000 }, { "LEFT", 0x0001 }, { "RIGHT", 0x0002 }, { "DOWN", 0x0004 }, { "UP", 0x0008 },
        };
        uint32_t field = Input_Field();
        while (m_next < m_script.size() && m_script[m_next].field <= field)
        {
            const Event& e = m_script[m_next++];
            if (e.what == "point") { m_aim = true; m_px = e.x; m_py = e.y; }
            else if (e.what == "nopoint") m_aim = false;
            else if (e.what == "stick") { m_sx = e.x; m_sy = e.y; }
            else if (e.what == "shake on") m_shake = true;
            else if (e.what == "shake off") m_shake = false;
            else if (e.what == "unplug" || e.what == "plug")
            {
                m_nunchuk = e.what == "plug";
                m_extInit = false;   // a new extension starts encrypted
                Queue(Status());
            }
            else if (e.what.starts_with("press ") || e.what.starts_with("release "))
            {
                bool down = e.what[0] == 'p';
                std::string b = e.what.substr(down ? 6 : 8);
                if (b == "Z") m_z = down;
                else if (b == "C") m_c = down;
                for (auto& k : kButtons)
                    if (b == k.name) m_buttons = down ? (m_buttons | k.bit) : (m_buttons & ~k.bit);
            }
            LOG_INFO("simulated Wii Remote: field {}: {}", field, e.what);
        }
    }
    uint8_t* Space(bool registers, uint32_t addr)
    {
        if (!registers) return addr < sizeof(m_eeprom) ? m_eeprom + addr : nullptr;
        if ((addr & 0xFFFF00) == 0xA40000) return m_ext + (addr & 0xFF);
        if ((addr & 0xFFFF00) == 0xB00000) return m_ir + (addr & 0xFF);
        return nullptr;
    }
    void Queue(std::vector<uint8_t> r) { r.resize(22); m_queue.push_back(std::move(r)); }
    std::vector<uint8_t> Status()
    {
        return { 0x20, (uint8_t)(m_buttons & 0x1F), (uint8_t)((m_buttons >> 8) & 0x9F),
                 (uint8_t)((m_nunchuk ? 0x02 : 0) | (m_irClock ? 0x08 : 0) | (m_leds << 4)), 0, 0, 0xC0 };
    }
    std::vector<uint8_t> Data()
    {
        std::vector<uint8_t> r(22, 0);
        r[0] = 0x37;
        r[1] = (uint8_t)(m_buttons & 0x1F);
        r[2] = (uint8_t)((m_buttons >> 8) & 0x9F);
        // accelerometer: level, buttons up (z = +1 g); a shake swings x
        float ax = 0, ay = 0, az = 1;
        if (m_shake) ax = (NowMs() / 50) % 2 ? 2.5f : -2.5f;
        auto acc = [](float g) { return std::clamp((int)std::lround(512 + g * 104), 0, 1023); };
        int x = acc(ax), y = acc(ay), z = acc(az);
        r[3] = (uint8_t)(x >> 2); r[4] = (uint8_t)(y >> 2); r[5] = (uint8_t)(z >> 2);
        r[1] |= (uint8_t)((x & 3) << 5);
        r[2] |= (uint8_t)(((y >> 1) & 1) << 5) | (uint8_t)(((z >> 1) & 1) << 6);
        // IR (basic mode, only once the camera is set up): two dots placed as motion.cpp
        // places them for the same pointer, in camera rows (WPAD's y turned over, 767 - y)
        bool irOn = m_irClock && m_irLogic && m_ir[0x33] == 1 && m_ir[0x30] == 0x08;
        uint16_t dx[4] = { 0x3FF, 0x3FF, 0x3FF, 0x3FF }, dy[4] = { 0x3FF, 0x3FF, 0x3FF, 0x3FF };
        if (irOn && m_aim)
        {
            float u = 0.5f + 0.5f * m_px, v = 0.5f + 0.5f * m_py;
            int cx = (int)(512 + (0.5f - u) * 460.0f), cy = (int)(277 + (0.5f - v) * 452.0f);
            dx[0] = (uint16_t)std::clamp(cx - 180, 0, 1023); dx[1] = (uint16_t)std::clamp(cx + 180, 0, 1023);
            dy[0] = dy[1] = (uint16_t)(767 - std::clamp(cy, 0, 767));
        }
        for (int p = 0; p < 2; p++)
        {
            uint8_t* b = &r[6 + p * 5];
            uint16_t x1 = dx[p * 2], y1 = dy[p * 2], x2 = dx[p * 2 + 1], y2 = dy[p * 2 + 1];
            b[0] = (uint8_t)x1; b[1] = (uint8_t)y1;
            b[2] = (uint8_t)(((y1 >> 8) & 3) << 6 | ((x1 >> 8) & 3) << 4 | ((y2 >> 8) & 3) << 2 | ((x2 >> 8) & 3));
            b[3] = (uint8_t)x2; b[4] = (uint8_t)y2;
        }
        // Nunchuk: readable only after the unencrypted setup (0x55 to 0xF0); else 0xFF as an
        // encrypted, unset extension reads
        uint8_t* e = &r[16];
        if (m_nunchuk && m_extInit)
        {
            auto axis = [](float v) { return (uint8_t)std::clamp((int)std::lround(128 + v * 98), 0, 255); };
            e[0] = axis(m_sx); e[1] = axis(m_sy);
            e[2] = 128; e[3] = 128; e[4] = 0xB3;   // level: z = +1 g
            e[5] = (uint8_t)((m_z ? 0 : 1) | (m_c ? 0 : 2));   // active low
        }
        else
            memset(e, 0xFF, 6);
        return r;
    }

    uint8_t m_eeprom[0x1700] = {}, m_ext[256] = {}, m_ir[256] = {};
    std::deque<std::vector<uint8_t>> m_queue;
    bool m_rumble = false, m_loggedRumble = false, m_continuous = false, m_irClock = false, m_irLogic = false;
    bool m_nunchuk = true, m_extInit = false;
    uint8_t m_mode = 0x30, m_leds = 0;
    uint64_t m_lastData = 0;
    std::vector<Event> m_script;
    size_t m_next = 0;
    bool m_aim = false, m_shake = false, m_z = false, m_c = false;
    float m_px = 0, m_py = 0, m_sx = 0, m_sy = 0;
    uint16_t m_buttons = 0;
};

// ---------------------------------------------------------------- the remote
struct Calib
{
    int zero[3] = { 512, 512, 512 };
    int one[3] = { 616, 616, 616 };
};
struct NunCalib
{
    int zero[3] = { 512, 512, 512 }, one[3] = { 716, 716, 716 };
    int min[2] = { 30, 30 }, max[2] = { 226, 226 }, centre[2] = { 128, 128 };
};

std::mutex s_mutex;
RealRemoteState s_state{};
bool s_connected = false;
std::string s_status = "Off";
std::thread s_thread;
std::atomic<bool> s_stop{ false };
std::atomic<bool> s_rumble{ false };
bool s_running = false;

void SetStatus(std::string s)
{
    std::lock_guard lk(s_mutex);
    s_status = std::move(s);
}

class Remote
{
public:
    explicit Remote(std::unique_ptr<Transport> t) : m_t(std::move(t)) {}

    // Runs until the remote disconnects or the driver stops.
    void Run()
    {
        LOG_INFO("Wii Remote: connected ({})", m_t->Name());
        Send({ 0x11, 0x10 });   // player 1 LED
        ReadMemory(false, 0x16, 10);
        if (!SetUpCamera()) { LOG_WARN("Wii Remote: the IR camera did not answer"); }
        Send({ 0x15, 0x00 });   // status: extension present?
        SetReporting();
        uint64_t lastStatus = NowMs(), lastData = NowMs();
        bool rumble = false;
        uint8_t buf[64];
        while (!s_stop)
        {
            if (s_rumble != rumble)
            {
                rumble = s_rumble;
                Send({ 0x10, 0x00 });
            }
            int n = m_t->Read(buf, sizeof(buf), 20);
            uint64_t now = NowMs();
            if (n < 0) break;   // gone
            if (n == 0)
            {
                if (now - lastData > 3000)
                {
                    // nothing for 3 s: ask for a status (and set the mode again); a remote that
                    // was switched off stays silent and is dropped
                    if (now - lastStatus > 3000)
                    {
                        lastStatus = now;
                        if (!Send({ 0x15, 0x00 })) break;
                        SetReporting();
                    }
                    if (now - lastData > 10000) break;
                }
                continue;
            }
            lastData = now;
            Handle(buf, n);
            if (m_extChanged)
            {
                m_extChanged = false;
                if (m_extPresent) SetUpExtension();
                else { m_nunchuk = false; LOG_INFO("Wii Remote: extension removed"); }
                SetReporting();
            }
        }
        std::lock_guard lk(s_mutex);
        s_connected = false;
        LOG_INFO("Wii Remote: disconnected ({})", m_t->Name());
    }

private:
    bool Send(std::vector<uint8_t> r)
    {
        if (r.size() >= 2) r[1] = (uint8_t)((r[1] & ~1) | (s_rumble ? 1 : 0));
        return m_t->Write(r.data(), (int)r.size());
    }
    void SetReporting() { Send({ 0x12, 0x04, 0x37 }); }   // continuous: buttons, accel, IR basic, 6 extension bytes

    bool WriteRegister(uint32_t addr, std::initializer_list<uint8_t> data)
    {
        std::vector<uint8_t> r(22, 0);
        r[0] = 0x16; r[1] = 0x04;
        r[2] = (uint8_t)(addr >> 16); r[3] = (uint8_t)(addr >> 8); r[4] = (uint8_t)addr;
        r[5] = (uint8_t)data.size();
        std::copy(data.begin(), data.end(), r.begin() + 6);
        if (!Send(r)) return false;
        return WaitFor(0x22, 300, 0x16);
    }
    void ReadMemory(bool registers, uint32_t addr, uint16_t size)
    {
        Send({ 0x17, (uint8_t)(registers ? 0x04 : 0x00), (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr,
               (uint8_t)(size >> 8), (uint8_t)size });
        WaitFor(0x21, 300);
    }
    // Reads reports (handling them) until one with this ID arrives; for 0x22 the
    // acknowledgement of output report `acked`, which must report success.
    bool WaitFor(uint8_t id, int ms, uint8_t acked = 0)
    {
        uint64_t end = NowMs() + ms;
        uint8_t buf[64];
        while (NowMs() < end)
        {
            int n = m_t->Read(buf, sizeof(buf), 20);
            if (n < 0) return false;
            if (n == 0) continue;
            Handle(buf, n);
            if (buf[0] != id) continue;
            if (id != 0x22) return true;
            if (n >= 5 && buf[3] == acked) return buf[4] == 0;
        }
        return false;
    }
    // IR camera, basic mode, the Wii's sensitivity level 3 (wiibrew)
    bool SetUpCamera()
    {
        Send({ 0x13, 0x04 });
        Send({ 0x1A, 0x04 });
        bool ok = WriteRegister(0xB00030, { 0x08 });
        ok &= WriteRegister(0xB00000, { 0x02, 0x00, 0x00, 0x71, 0x01, 0x00, 0xAA, 0x00, 0x64 });
        ok &= WriteRegister(0xB0001A, { 0x63, 0x03 });
        ok &= WriteRegister(0xB00033, { 0x01 });
        ok &= WriteRegister(0xB00030, { 0x08 });
        return ok;
    }
    void SetUpExtension()
    {
        // the unencrypted mode, then the ID and the calibration
        WriteRegister(0xA400F0, { 0x55 });
        WriteRegister(0xA400FB, { 0x00 });
        m_extId.clear();
        ReadMemory(true, 0xA400FA, 6);
        bool nunchuk = m_extId.size() == 6 && m_extId[2] == 0xA4 && m_extId[3] == 0x20 && m_extId[4] == 0x00 && m_extId[5] == 0x00;
        if (nunchuk) ReadMemory(true, 0xA40020, 16);
        m_nunchuk = nunchuk;
        LOG_INFO("Wii Remote: extension {}", nunchuk ? "Nunchuk" : m_extId.size() == 6 ? std::format("{:02x}{:02x} (not a Nunchuk; ignored)", m_extId[4], m_extId[5]) : "not identified");
    }

    void Handle(const uint8_t* b, int n)
    {
        if (n < 3) return;
        uint16_t buttons = (uint16_t)((b[1] & 0x1F) | ((b[2] & 0x9F) << 8));
        switch (b[0])
        {
        case 0x20:   // status
        {
            if (n < 7) return;
            bool ext = (b[3] & 0x02) != 0;
            m_battery = b[6];
            if (ext != m_extPresent)
            {
                // set up from the main loop, not while a setup step waits for its reply
                m_extPresent = ext;
                m_extChanged = true;
            }
            SetReporting();   // a status report stops data reporting
            Publish(buttons, nullptr, nullptr, nullptr);
            break;
        }
        case 0x21:   // memory data
        {
            if (n < 22) return;
            if ((b[3] & 0x0F) != 0) return;   // read error
            int size = (b[3] >> 4) + 1;
            uint16_t addr = (uint16_t)((b[4] << 8) | b[5]);
            const uint8_t* d = b + 6;
            if (addr == 0x0016 && size >= 8)
            {
                m_cal.zero[0] = d[0] << 2 | ((d[3] >> 4) & 3);
                m_cal.zero[1] = d[1] << 2 | ((d[3] >> 2) & 3);
                m_cal.zero[2] = d[2] << 2 | (d[3] & 3);
                m_cal.one[0] = d[4] << 2 | ((d[7] >> 4) & 3);
                m_cal.one[1] = d[5] << 2 | ((d[7] >> 2) & 3);
                m_cal.one[2] = d[6] << 2 | (d[7] & 3);
                for (int i = 0; i < 3; i++)
                    if (m_cal.one[i] - m_cal.zero[i] < 20) m_cal = Calib{};   // unprogrammed: defaults
                LOG_INFO("Wii Remote: accelerometer zero {},{},{} 1 g {},{},{}", m_cal.zero[0], m_cal.zero[1], m_cal.zero[2],
                         m_cal.one[0], m_cal.one[1], m_cal.one[2]);
            }
            else if (addr == 0x00FA && size >= 6)
                m_extId.assign(d, d + 6);
            else if (addr == 0x0020 && size >= 14)
            {
                NunCalib c;
                for (int i = 0; i < 3; i++)
                {
                    c.zero[i] = d[i] << 2 | ((d[3] >> (4 - 2 * i)) & 3);
                    c.one[i] = d[4 + i] << 2 | ((d[7] >> (4 - 2 * i)) & 3);
                }
                c.max[0] = d[8]; c.min[0] = d[9]; c.centre[0] = d[10];
                c.max[1] = d[11]; c.min[1] = d[12]; c.centre[1] = d[13];
                bool sane = true;
                for (int i = 0; i < 2; i++) sane &= c.min[i] < c.centre[i] && c.centre[i] < c.max[i];
                for (int i = 0; i < 3; i++) sane &= c.one[i] - c.zero[i] >= 20;
                m_ncal = sane ? c : NunCalib{};
            }
            break;
        }
        case 0x37:   // data
        {
            if (n < 22) return;
            int ax = b[3] << 2 | ((b[1] >> 5) & 3);
            int ay = b[4] << 2 | ((b[2] >> 4) & 2);
            int az = b[5] << 2 | ((b[2] >> 5) & 2);
            float acc[3] = { (float)ax, (float)ay, (float)az };
            for (int i = 0; i < 3; i++) acc[i] = (acc[i] - m_cal.zero[i]) / (float)(m_cal.one[i] - m_cal.zero[i]);
            RealRemoteState::Dot dots[4];
            for (int p = 0; p < 2; p++)
            {
                const uint8_t* d = b + 6 + p * 5;
                uint16_t x1 = (uint16_t)(d[0] | ((d[2] >> 4) & 3) << 8), y1 = (uint16_t)(d[1] | ((d[2] >> 6) & 3) << 8);
                uint16_t x2 = (uint16_t)(d[3] | (d[2] & 3) << 8), y2 = (uint16_t)(d[4] | ((d[2] >> 2) & 3) << 8);
                dots[p * 2] = { x1, y1, x1 != 0x3FF && y1 != 0x3FF };
                dots[p * 2 + 1] = { x2, y2, x2 != 0x3FF && y2 != 0x3FF };
            }
            Publish(buttons, acc, dots, m_nunchuk ? b + 16 : nullptr);
            break;
        }
        default:
            break;
        }
    }

    void Publish(uint16_t buttons, const float* acc, const RealRemoteState::Dot* dots, const uint8_t* ext)
    {
        std::lock_guard lk(s_mutex);
        RealRemoteState& s = s_state;
        s.buttons = buttons;
        if (acc) memcpy(s.acc, acc, sizeof(s.acc));
        if (dots) memcpy(s.dots, dots, sizeof(s.dots));
        s.nunchuk = m_nunchuk;
        s.battery = m_battery;
        if (ext)
        {
            if (!(ext[5] & 1)) s.buttons |= 0x2000;   // Z (active low)
            if (!(ext[5] & 2)) s.buttons |= 0x4000;   // C
            for (int i = 0; i < 2; i++)
            {
                int v = ext[i], c = m_ncal.centre[i];
                float r = v >= c ? (float)(v - c) / std::max(1, m_ncal.max[i] - c) : (float)(v - c) / std::max(1, c - m_ncal.min[i]);
                s.stick[i] = std::clamp(r, -1.0f, 1.0f);
            }
            int raw[3] = { ext[2] << 2 | ((ext[5] >> 2) & 3), ext[3] << 2 | ((ext[5] >> 4) & 3), ext[4] << 2 | ((ext[5] >> 6) & 3) };
            for (int i = 0; i < 3; i++) s.nunAcc[i] = (raw[i] - m_ncal.zero[i]) / (float)(m_ncal.one[i] - m_ncal.zero[i]);
        }
        else if (!m_nunchuk)
        {
            s.stick[0] = s.stick[1] = 0;
            s.nunAcc[0] = s.nunAcc[1] = 0;
            s.nunAcc[2] = 1;
        }
        if (!s_connected)
        {
            s_connected = true;
        }
        s_status = std::format("Connected: {}{}, battery {}%", m_t->Name(), m_nunchuk ? " with a Nunchuk" : "",
                               std::min(100, m_battery * 100 / 0xC8));
    }

    std::unique_ptr<Transport> m_t;
    Calib m_cal;
    NunCalib m_ncal;
    bool m_extPresent = false, m_extChanged = false, m_nunchuk = false;
    std::vector<uint8_t> m_extId;
    uint8_t m_battery = 0;
};

// Opens remotes that answer a status request. Devices that stay silent (an empty DolphinBar
// slot, a remote that is paired but off) are tried again later.
std::unique_ptr<Transport> FindRemote(std::map<std::string, uint64_t>& silentUntil)
{
    if (getenv("BKR_FAKE_WIIMOTE")) return std::make_unique<FakeTransport>();
    std::unique_ptr<Transport> found;
    for (uint16_t pid : kRemotePids)
    {
        SDL_hid_device_info* list = SDL_hid_enumerate(kNintendo, pid);
        for (SDL_hid_device_info* d = list; d && !found; d = d->next)
        {
            std::string path = d->path ? d->path : "";
            auto it = silentUntil.find(path);
            if (it != silentUntil.end() && NowMs() < it->second) continue;
            SDL_hid_device* dev = SDL_hid_open_path(d->path);
            if (!dev) continue;
            std::string name = pid == 0x0330 ? "Wii Remote Plus" : "Wii Remote";
            auto t = std::make_unique<HidTransport>(dev, path, name);
            uint8_t req[2] = { 0x15, 0x00 };
            bool answered = false;
            if (t->Write(req, 2))
            {
                uint8_t buf[64];
                uint64_t end = NowMs() + 400;
                while (NowMs() < end && !answered)
                {
                    int n = t->Read(buf, sizeof(buf), 50);
                    if (n < 0) break;
                    answered = n > 0;
                }
            }
            if (answered) found = std::move(t);
            else silentUntil[path] = NowMs() + 5000;
        }
        SDL_hid_free_enumeration(list);
        if (found) break;
    }
    return found;
}

void Run()
{
    SDL_hid_init();
    std::map<std::string, uint64_t> silent;
    SetStatus("No Wii Remote found. Pair one with \"Pair a Wii Remote\", or use a DolphinBar in mode 4.");
    while (!s_stop)
    {
        auto t = FindRemote(silent);
        if (!t)
        {
            for (int i = 0; i < 20 && !s_stop; i++) SDL_Delay(100);   // look again in 2 s
            continue;
        }
        Remote r(std::move(t));
        r.Run();
        if (getenv("BKR_FAKE_WIIMOTE")) break;
        SetStatus("The Wii Remote disconnected. Press a button on it to reconnect.");
    }
}
}   // namespace

void RealRemote_Apply()
{
    bool want = g_config.realRemote;
    if (want == s_running) return;
    // a thread still running when main returns (the launcher closed) would abort the exit
    static bool hooked = false;
    if (!hooked)
    {
        hooked = true;
        std::atexit([] {
            s_stop = true;
            if (s_thread.joinable()) s_thread.join();
        });
    }
    if (s_thread.joinable())
    {
        s_stop = true;
        s_thread.join();
    }
    s_stop = false;
    {
        std::lock_guard lk(s_mutex);
        s_connected = false;
        s_status = "Off";
        s_state = {};
        s_state.acc[2] = s_state.nunAcc[2] = 1.0f;   // level until the first report
    }
    s_running = want;
    if (want) s_thread = std::thread(Run);
}

bool RealRemote_Get(RealRemoteState& out)
{
    std::lock_guard lk(s_mutex);
    if (!s_connected) return false;
    out = s_state;
    return true;
}

void RealRemote_SetRumble(bool on) { s_rumble = on; }

std::string RealRemote_Status()
{
    std::lock_guard lk(s_mutex);
    return s_status;
}
