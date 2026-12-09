// DSU (cemuhook) client: see dsu.h. Protocol (little-endian), as servers and Dolphin use it:
//   header (16 bytes): "DSUC" (client) / "DSUS" (server), u16 version 1001, u16 length of
//   the rest (from the message type on), u32 CRC-32 of the whole packet with this field 0,
//   u32 sender id; then u32 message type: 0x100001 controller info, 0x100002 pad data.
//   Pad-data request: u8 registration (1 = by slot), u8 slot, u8 mac[6]. Servers stop sending
//   when a client hasn't asked again for a few seconds, so the request repeats every second.
//   Pad-data reply (100 bytes): slot 20, state 21 (2 = connected), model 22 (2 = full gyro),
//   buttons 36/37, PS 38, touch 39, sticks 40-43, analog buttons 44-55, touches 56-67,
//   motion timestamp 68 (u64 us), accel 76/80/84 (g), gyro 88/92/96 (deg/s pitch, yaw, roll).
#include "dsu.h"
#include "../config.h"
#include "../log.h"

#include <algorithm>
#include <atomic>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using Socket = SOCKET;
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
#define INVALID_SOCKET (-1)
#define closesocket close
#endif

namespace
{
constexpr uint16_t kVersion = 1001;
constexpr uint32_t kMsgInfo = 0x100001, kMsgData = 0x100002;

std::mutex s_mutex;
DsuState s_state{};
uint64_t s_stateAt = 0;          // steady ms when the last pad data arrived (0 = never)
uint8_t s_slotModel[4] = {};     // from info replies: 0 none, 1 partial gyro, 2 full gyro
uint8_t s_slotState[4] = {};
std::string s_status = "Off";
std::thread s_thread;
std::atomic<bool> s_stop{ false };
std::string s_runningFor;        // "server|slot" the thread runs for ("" = stopped)
float s_accYaw = 0, s_accPitch = 0;   // rotation since Dsu_TakeRotation (degrees)
uint64_t s_lastMotionUs = 0, s_lastArrivalUs = 0;

uint64_t NowMs()
{
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

uint32_t Crc32(const uint8_t* p, size_t n)
{
    static uint32_t table[256];
    static bool init = false;
    if (!init)
    {
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

template <class T> T Get(const uint8_t* p) { T v; memcpy(&v, p, sizeof(T)); return v; }
template <class T> void Put(uint8_t* p, T v) { memcpy(p, &v, sizeof(T)); }

// header + message type + payload, CRC filled in
std::vector<uint8_t> Packet(uint32_t id, uint32_t type, const std::vector<uint8_t>& payload)
{
    std::vector<uint8_t> b(20 + payload.size());
    memcpy(b.data(), "DSUC", 4);
    Put<uint16_t>(&b[4], kVersion);
    Put<uint16_t>(&b[6], (uint16_t)(4 + payload.size()));
    Put<uint32_t>(&b[8], 0);
    Put<uint32_t>(&b[12], id);
    Put<uint32_t>(&b[16], type);
    if (!payload.empty()) memcpy(&b[20], payload.data(), payload.size());
    Put<uint32_t>(&b[8], Crc32(b.data(), b.size()));
    return b;
}

void SetStatus(std::string s)
{
    std::lock_guard lk(s_mutex);
    s_status = std::move(s);
}

void ParseData(const uint8_t* b)
{
    DsuState s{};
    uint8_t b1 = b[36], b2 = b[37];
    if (b1 & 0x80) s.pad |= DSU_LEFT;
    if (b1 & 0x40) s.pad |= DSU_DOWN;
    if (b1 & 0x20) s.pad |= DSU_RIGHT;
    if (b1 & 0x10) s.pad |= DSU_UP;
    if (b1 & 0x08) s.pad |= DSU_START;
    if (b1 & 0x04) s.pad |= DSU_RSTICK;
    if (b1 & 0x02) s.pad |= DSU_LSTICK;
    if (b1 & 0x01) s.pad |= DSU_BACK;
    if (b2 & 0x80) s.pad |= DSU_WEST;     // Square / Y
    if (b2 & 0x40) s.pad |= DSU_SOUTH;    // Cross / B
    if (b2 & 0x20) s.pad |= DSU_EAST;     // Circle / A
    if (b2 & 0x10) s.pad |= DSU_NORTH;    // Triangle / X
    if (b2 & 0x08) s.pad |= DSU_RSHOULDER;
    if (b2 & 0x04) s.pad |= DSU_LSHOULDER;
    if (b[38]) s.pad |= DSU_GUIDE;
    s.touchClick = b[39] != 0;
    auto stick = [](uint8_t v) { return std::clamp(((int)v - 128) / 127.0f, -1.0f, 1.0f); };
    s.lx = stick(b[40]);
    s.ly = stick(b[41]);
    s.rx = stick(b[42]);
    s.ry = stick(b[43]);
    s.r2 = b[54] / 255.0f;
    s.l2 = b[55] / 255.0f;
    if (b2 & 0x02) s.r2 = std::max(s.r2, 1.0f);   // digital-only triggers
    if (b2 & 0x01) s.l2 = std::max(s.l2, 1.0f);
    s.motionUs = Get<uint64_t>(b + 68);
    for (int i = 0; i < 3; i++)
    {
        s.accel[i] = Get<float>(b + 76 + 4 * i);
        s.gyro[i] = Get<float>(b + 88 + 4 * i);
    }
    // time covered by this sample: the server's motion clock, else the arrival time
    uint64_t arrival = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now().time_since_epoch()).count();
    std::lock_guard lk(s_mutex);
    float dt = 0.0f;
    if (s.motionUs && s_lastMotionUs && s.motionUs > s_lastMotionUs) dt = (s.motionUs - s_lastMotionUs) / 1e6f;
    else if (!s.motionUs && s_lastArrivalUs) dt = (arrival - s_lastArrivalUs) / 1e6f;
    bool newMotion = !s.motionUs || s.motionUs != s_lastMotionUs;
    s_lastMotionUs = s.motionUs;
    s_lastArrivalUs = arrival;
    if (newMotion && dt > 0.0f && dt < 0.1f)
    {
        auto dz = [](float v) { return std::abs(v) < 0.6f ? 0.0f : v; };   // resting noise
        s_accPitch += dz(s.gyro[0]) * dt;
        // the protocol's yaw is + turning right (Dolphin's DSU client: "Gyro Yaw Right" is the
        // positive side) and pitch + tilting up; Dsu_TakeRotation gives yaw + turning left
        s_accYaw -= dz(s.gyro[1]) * dt;
    }
    s_state = s;
    s_stateAt = NowMs();
}

void Run(std::string server, int slot)
{
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    std::string host = server, port = "26760";
    if (size_t c = server.rfind(':'); c != std::string::npos) host = server.substr(0, c), port = server.substr(c + 1);
    addrinfo hints{}, *ai = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &ai) != 0 || !ai)
    {
        SetStatus(std::format("Server address not understood: {}", server));
        LOG_WARN("DSU: cannot resolve {}", server);
        return;
    }
    sockaddr_in to{};
    memcpy(&to, ai->ai_addr, sizeof(to));
    freeaddrinfo(ai);
    Socket sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET)
    {
        SetStatus("No network socket");
        return;
    }
#ifdef _WIN32
    DWORD tmo = 100;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof(tmo));
#else
    timeval tmo{ 0, 100000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
#endif
    uint32_t id = (uint32_t)NowMs() ^ 0x5D5C0000u;
    LOG_INFO("DSU: asking {} for slot {}", server, slot + 1);
    SetStatus(std::format("Waiting for a DSU server at {}", server));
    uint64_t lastReq = 0;
    bool announced = false;
    uint8_t buf[512];
    while (!s_stop)
    {
        uint64_t now = NowMs();
        if (now - lastReq >= 1000)
        {
            lastReq = now;
            std::vector<uint8_t> info = { 4, 0, 0, 0, 0, 1, 2, 3 };   // i32 count, slots
            auto pi = Packet(id, kMsgInfo, info);
            std::vector<uint8_t> req = { 1, (uint8_t)slot, 0, 0, 0, 0, 0, 0 };
            auto pd = Packet(id, kMsgData, req);
            sendto(sock, (const char*)pi.data(), (int)pi.size(), 0, (sockaddr*)&to, sizeof(to));
            sendto(sock, (const char*)pd.data(), (int)pd.size(), 0, (sockaddr*)&to, sizeof(to));
            std::lock_guard lk(s_mutex);
            if (s_stateAt && now - s_stateAt > 3000)
            {
                s_stateAt = 0;
                s_status = std::format("Lost the DSU server at {}", server);
                announced = false;
                LOG_INFO("DSU: no data from {} for 3 s", server);
            }
        }
        int n = (int)recv(sock, (char*)buf, sizeof(buf), 0);
        if (n < 20 || memcmp(buf, "DSUS", 4) != 0) continue;
        uint16_t len = Get<uint16_t>(buf + 6);
        if (16u + len > (unsigned)n) continue;
        uint32_t crc = Get<uint32_t>(buf + 8);
        Put<uint32_t>(buf + 8, 0);
        if (Crc32(buf, 16 + len) != crc) continue;
        uint32_t type = Get<uint32_t>(buf + 16);
        if (16 + len < 31) continue;
        uint8_t s = buf[20];
        if (s >= 4) continue;
        if (type == kMsgInfo)
        {
            std::lock_guard lk(s_mutex);
            s_slotState[s] = buf[21];
            s_slotModel[s] = buf[22];
        }
        else if (type == kMsgData && s == slot && 16 + len >= 100)
        {
            ParseData(buf);
            if (!announced)
            {
                announced = true;
                uint8_t model = buf[22];
                LOG_INFO("DSU: receiving slot {} from {} ({})", slot + 1, server,
                         model == 2 ? "gyro and accelerometer" : model == 1 ? "partial motion" : "no motion");
                SetStatus(std::format("Connected: slot {} at {} ({})", slot + 1, server,
                                      model == 2 ? "gyro and accelerometer" : model == 1 ? "partial motion" : "no motion"));
            }
        }
    }
    closesocket(sock);
}
}   // namespace

void Dsu_Apply()
{
    std::string want = g_config.dsuEnabled ? std::format("{}|{}", g_config.dsuServer, g_config.dsuSlot) : "";
    if (want == s_runningFor) return;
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
        s_stateAt = 0;
        s_accYaw = s_accPitch = 0;
        s_lastMotionUs = s_lastArrivalUs = 0;
        memset(s_slotState, 0, sizeof(s_slotState));
        s_status = "Off";
    }
    s_runningFor = want;
    if (want.empty()) return;
    s_thread = std::thread(Run, g_config.dsuServer.empty() ? std::string("127.0.0.1:26760") : g_config.dsuServer,
                           std::clamp(g_config.dsuSlot, 1, 4) - 1);
}

bool Dsu_Read(DsuState& out)
{
    std::lock_guard lk(s_mutex);
    if (!s_stateAt || NowMs() - s_stateAt > 500) return false;
    out = s_state;
    return true;
}

void Dsu_TakeRotation(float& yawDeg, float& pitchDeg)
{
    std::lock_guard lk(s_mutex);
    yawDeg = s_accYaw;
    pitchDeg = s_accPitch;
    s_accYaw = s_accPitch = 0;
}

std::string Dsu_Status()
{
    std::lock_guard lk(s_mutex);
    std::string s = s_status;
    std::string slots;
    for (int i = 0; i < 4; i++)
        if (s_slotState[i] == 2) slots += std::format("{}{}", slots.empty() ? "" : ", ", i + 1);
    if (!slots.empty()) s += std::format(". Server has controllers in slot {}", slots);
    return s;
}

uint32_t Dsu_ButtonFromName(const std::string& n)
{
    static const struct { const char* name; uint32_t bit; } map[] = {
        { "a", DSU_SOUTH }, { "b", DSU_EAST }, { "x", DSU_WEST }, { "y", DSU_NORTH },
        { "back", DSU_BACK }, { "guide", DSU_GUIDE }, { "start", DSU_START },
        { "leftstick", DSU_LSTICK }, { "rightstick", DSU_RSTICK },
        { "leftshoulder", DSU_LSHOULDER }, { "rightshoulder", DSU_RSHOULDER },
        { "dpup", DSU_UP }, { "dpdown", DSU_DOWN }, { "dpleft", DSU_LEFT }, { "dpright", DSU_RIGHT },
    };
    for (auto& m : map)
        if (n == m.name) return m.bit;
    return 0;
}
