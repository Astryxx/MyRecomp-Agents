// Wii Remote pairing (see wiimote_pair.h).
//
// The remote asks for a legacy PIN of six bytes: an address written least significant byte
// first (BLUETOOTH_ADDRESS::rgBytes order, the address "backwards"). After the red SYNC button
// it is the PC adapter's address and the pairing is permanent (the remote then reconnects
// with any button); after 1 + 2 it is the remote's own address. Both are tried, in that order.
// A remote Windows still remembers but that is not connected (a failed attempt in Windows'
// settings, or a pairing with another adapter) blocks a new pairing, so it is removed first,
// as Dolphin does. Then the HID service is enabled: Windows connects the remote and creates
// its HID device, which the driver picks up within 2 s.
#include "wiimote_pair.h"
#include "../log.h"

#include <atomic>
#include <format>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <bluetoothapis.h>
#pragma comment(lib, "bthprops.lib")
#endif

namespace
{
std::mutex s_mutex;
std::string s_status;
std::atomic<bool> s_busy{ false };

void SetStatus(std::string text)
{
    LOG_INFO("Wii Remote pairing: {}", text);
    std::lock_guard lk(s_mutex);
    s_status = std::move(text);
}

#ifdef _WIN32
// the Bluetooth HID service class, {00001124-0000-1000-8000-00805F9B34FB}
constexpr GUID kHidService = { 0x00001124, 0x0000, 0x1000, { 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB } };
// inquiries of about 2.6 s each: about 30 s, longer than a remote stays in sync mode (about 20 s)
constexpr int kSearches = 12;

bool IsRemote(const BLUETOOTH_DEVICE_INFO& d)
{
    return wcsncmp(d.szName, L"Nintendo RVL-CNT-01", 19) == 0;   // also matches -TR
}

std::string AddrText(const BLUETOOTH_ADDRESS& a)
{
    const BYTE* b = a.rgBytes;
    return std::format("{:02X}:{:02X}:{:02X}:{:02X}:{:02X}:{:02X}", b[5], b[4], b[3], b[2], b[1], b[0]);
}

BOOL CALLBACK OnAuthenticate(LPVOID param, PBLUETOOTH_AUTHENTICATION_CALLBACK_PARAMS p)
{
    const auto* pin = static_cast<const BLUETOOTH_ADDRESS*>(param);
    BLUETOOTH_AUTHENTICATE_RESPONSE r{};
    r.bthAddressRemote = p->deviceInfo.Address;
    r.authMethod = p->authenticationMethod;
    if (p->authenticationMethod == BLUETOOTH_AUTHENTICATION_METHOD_LEGACY)
    {
        memcpy(r.pinInfo.pin, pin->rgBytes, 6);
        r.pinInfo.pinLength = 6;
    }
    else
        r.negativeResponse = TRUE;   // a Wii Remote only does legacy PINs
    return BluetoothSendAuthenticationResponseEx(nullptr, &r) == ERROR_SUCCESS;
}

DWORD Authenticate(HANDLE radio, BLUETOOTH_DEVICE_INFO& dev, BLUETOOTH_ADDRESS pin)
{
    HBLUETOOTH_AUTHENTICATION_REGISTRATION reg = nullptr;
    DWORD r = BluetoothRegisterForAuthenticationEx(&dev, &reg, OnAuthenticate, &pin);
    if (r != ERROR_SUCCESS) return r;
    r = BluetoothAuthenticateDeviceEx(nullptr, radio, &dev, nullptr, MITMProtectionNotRequired);
    BluetoothUnregisterAuthentication(reg);
    return r;
}

enum class Outcome { Skip, Done };

Outcome Pair(HANDLE radio, const BLUETOOTH_RADIO_INFO& ri, BLUETOOTH_DEVICE_INFO& d)
{
    const std::string addr = AddrText(d.Address);
    if (d.fConnected)
    {
        SetStatus(std::format("A Wii Remote ({}) is already connected.", addr));
        return Outcome::Done;
    }
    if (d.fRemembered)
    {
        DWORD r = BluetoothRemoveDevice(&d.Address);
        LOG_INFO("Wii Remote pairing: removed Windows' old entry for {} (result {})", addr, r);
        return Outcome::Skip;   // the next search finds it as a new device
    }
    SetStatus(std::format("Found a Wii Remote ({}); pairing...", addr));
    enum class By { Sync, OneTwo, None } by = By::Sync;
    DWORD a = Authenticate(radio, d, ri.address);
    if (a != ERROR_SUCCESS)
    {
        DWORD b = Authenticate(radio, d, d.Address);
        by = b == ERROR_SUCCESS ? By::OneTwo : By::None;
        LOG_INFO("Wii Remote pairing: SYNC PIN result {}, 1+2 PIN result {}", a, b);
    }
    DWORD s = BluetoothSetServiceState(radio, &d, &kHidService, BLUETOOTH_SERVICE_ENABLE);
    if (s != ERROR_SUCCESS)
    {
        SetStatus(std::format("Windows refused the remote's input service (error {}). Press SYNC and try again.", s));
        return Outcome::Skip;
    }
    if (by == By::Sync)
        SetStatus(std::format("Paired ({}, by the SYNC button). It connects in a few seconds, and later "
                              "reconnects when you press any button.", addr));
    else if (by == By::OneTwo)
        SetStatus(std::format("Paired ({}, by 1 + 2). It connects in a few seconds. For a pairing that lasts, "
                              "pair again with the red SYNC button.", addr));
    else
        SetStatus(std::format("Connected without pairing ({}). Next time, pair again here after turning it on.", addr));
    return Outcome::Done;
}

void Search()
{
    SetStatus("Searching: press the red SYNC button under the remote's battery cover (or hold 1 and 2)...");
    for (int i = 0; i < kSearches; i++)
    {
        BLUETOOTH_FIND_RADIO_PARAMS rp{ sizeof(rp) };
        HANDLE radio = nullptr;
        HBLUETOOTH_RADIO_FIND rf = BluetoothFindFirstRadio(&rp, &radio);
        if (!rf)
        {
            SetStatus("No Bluetooth adapter found, or Bluetooth is turned off.");
            return;
        }
        bool done = false;
        do
        {
            BLUETOOTH_RADIO_INFO ri{ sizeof(ri) };
            if (BluetoothGetRadioInfo(radio, &ri) == ERROR_SUCCESS)
            {
                BLUETOOTH_DEVICE_SEARCH_PARAMS sp{ sizeof(sp) };
                sp.fReturnAuthenticated = sp.fReturnRemembered = sp.fReturnUnknown = sp.fReturnConnected = TRUE;
                sp.fIssueInquiry = TRUE;
                sp.cTimeoutMultiplier = 2;   // units of 1.28 s
                sp.hRadio = radio;
                BLUETOOTH_DEVICE_INFO d{ sizeof(d) };
                if (HBLUETOOTH_DEVICE_FIND df = BluetoothFindFirstDevice(&sp, &d))
                {
                    do
                        done = IsRemote(d) && Pair(radio, ri, d) == Outcome::Done;
                    while (!done && BluetoothFindNextDevice(df, &d));
                    BluetoothFindDeviceClose(df);
                }
            }
            CloseHandle(radio);
        } while (!done && BluetoothFindNextRadio(rf, &radio));
        BluetoothFindRadioClose(rf);
        if (done) return;
    }
    SetStatus("No Wii Remote found. Press the red SYNC button under the battery cover, then try again.");
}
#endif
}   // namespace

bool WiimotePair_Supported()
{
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

void WiimotePair_Start()
{
#ifdef _WIN32
    if (s_busy.exchange(true)) return;
    // detached: Bluetooth inquiries cannot be interrupted, and a joinable thread left running
    // at exit would abort it
    std::thread([] {
        Search();
        s_busy = false;
    }).detach();
#endif
}

bool WiimotePair_Busy()
{
    return s_busy;
}

std::string WiimotePair_Status()
{
    std::lock_guard lk(s_mutex);
    return s_status;
}
