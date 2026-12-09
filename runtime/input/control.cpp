// Live control for test runs (--control <port>): a TCP server on 127.0.0.1 that takes script
// lines (the input script language: "press A", "point 0.1 -0.2", "shot name", "+30 release A")
// and queues them at the current video field. Extra commands:
//   frame          replies with the current field
//   luab <hex>     runs a compiled Lua 5.1 chunk (tools/luamini.py; the game has no Lua
//                  parser) in the game's script state at the next frame (kernel/debug_lua.cpp)
//   peek <addr> [n] replies with n (default 1, at most 64) big-endian words of guest memory from
//                  addr (hex, MEM1 or MEM2 only), read without stopping the game
//   screens        replies with the Flash screens loaded now (tag=swf, comma-separated;
//                  kernel/world_change.cpp tracks them): shows open popups, dialogs and menus
// Every line gets one reply: "ok <field it runs at>" or the field number.
// Debug aid only: it is off unless --control is given, and it listens on loopback only.
#include "input.h"
#include "../log.h"
#include "../kernel/memory.h"

void DebugLua_Queue(const std::string& code);   // kernel/debug_lua.cpp
std::string WorldChange_LoadedScreensText();     // kernel/world_change.cpp

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using Sock = SOCKET;
static void CloseSock(Sock s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using Sock = int;
static constexpr Sock INVALID_SOCKET = -1;
static void CloseSock(Sock s) { close(s); }
#endif

namespace
{
bool GuestRange(uint32_t a, uint32_t bytes)
{
    uint32_t phys = CanonAddr(a) & 0x3FFFFFFF;
    if (CanonAddr(a) < 0x80000000) return false;
    if (phys + bytes <= MEM1_SIZE) return true;
    return phys >= 0x10000000 && phys + bytes <= 0x10000000 + MEM2_SIZE;
}

std::string Peek(const std::string& args)
{
    uint32_t addr = 0, n = 1;
    char* end = nullptr;
    addr = (uint32_t)std::strtoul(args.c_str(), &end, 16);
    if (end && *end) n = (uint32_t)std::strtoul(end, nullptr, 10);
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    addr &= ~3u;
    if (!GuestRange(addr, n * 4)) return "bad address";
    std::string out;
    char w[12];
    for (uint32_t i = 0; i < n; i++)
    {
        std::snprintf(w, sizeof(w), i ? " %08x" : "%08x", Read32(CanonAddr(addr + i * 4)));
        out += w;
    }
    return out;
}

void Serve(Sock c)
{
    std::string buf;
    char tmp[512];
    for (;;)
    {
        int n = (int)recv(c, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        buf.append(tmp, (size_t)n);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos)
        {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string reply;
            if (line == "frame")
                reply = std::to_string(Input_Field());
            else if (line.rfind("luab ", 0) == 0)
            {
                std::string bytes;
                for (size_t i = 5; i + 1 < line.size(); i += 2)
                    bytes += (char)std::stoi(line.substr(i, 2), nullptr, 16);
                DebugLua_Queue(bytes);
                reply = "queued";
            }
            else if (line.rfind("peek ", 0) == 0)
                reply = Peek(line.substr(5));
            else if (line == "screens")
                reply = WorldChange_LoadedScreensText();
            else
                reply = "ok " + std::to_string(Input_Inject(line));
            reply += "\n";
            send(c, reply.c_str(), (int)reply.size(), 0);
        }
    }
    CloseSock(c);
}
}

void Control_Start(int port)
{
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    Sock s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) { LOG_WARN("control: no socket"); return; }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (sockaddr*)&a, sizeof(a)) != 0 || listen(s, 4) != 0)
    {
        LOG_WARN("control: cannot listen on 127.0.0.1:{}", port);
        CloseSock(s);
        return;
    }
    Input_Inject("log control started");   // scripted input from now on
    LOG_INFO("control: listening on 127.0.0.1:{}", port);
    std::thread([s] {
        for (;;)
        {
            Sock c = accept(s, nullptr, nullptr);
            if (c == INVALID_SOCKET) break;
            std::thread(Serve, c).detach();
        }
    }).detach();
}
