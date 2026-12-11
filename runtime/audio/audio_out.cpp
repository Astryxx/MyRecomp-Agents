// Audio output through SDL3 audio streams (WASAPI on Windows, PipeWire/PulseAudio/ALSA on
// Linux). The AI's DMA blocks go to one stream; each Wii Remote speaker gets its own.
#include "audio_out.h"
#include "../log.h"
#include "../config.h"

#include <SDL3/SDL.h>

#include "../save_transfer.h"
#ifdef __ANDROID__
#include "../kernel/host.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <vector>

static bool s_ok = false;
static SDL_AudioStream* s_stream = nullptr;   // the game's sound (s_out.stream)
static uint32_t s_rate = 0;
static std::vector<int16_t> s_staging;
static constexpr uint32_t BATCH_FRAMES_PER_SEC_DIV = 100;   // 10 ms batches
static constexpr uint32_t MAX_QUEUED_BATCHES = 8;            // more than this is dropped (latency)
float g_audioVolume = 1.0f;
int g_audioPeak = 0;                           // max |sample| since last status line
int g_audioUnderruns = 0, g_audioDrops = 0;   // since last status line
uint64_t g_audioFrames = 0;                    // stereo frames produced (total)
int g_audioRepeats = 0;                        // AI blocks identical to the previous one
FILE* g_audioDump = nullptr;   // --dump-audio: raw interleaved s16 stereo (host order)
bool g_audioMute = false;      // --mute (test runs)

// ---------------------------------------------------------------- sound capture
// The last 20 s of sound, kept for "Save the last 20 seconds of sound" (F1 > Audio, or
// Ctrl+Shift+A): game.wav is what the game produced, played.wav what was handed to the
// device (after volume, dropped batches left out), events.txt the underruns and drops.
namespace
{
constexpr uint32_t kCaptureSeconds = 20;
std::vector<int16_t> s_capGame, s_capPlayed;   // interleaved stereo rings
size_t s_capGamePos = 0, s_capPlayedPos = 0;
bool s_capGameFull = false, s_capPlayedFull = false;
std::vector<std::string> s_capEvents;
std::atomic<bool> s_capRequest{ false };
std::string s_capLastDir;
auto s_capT0 = std::chrono::steady_clock::now();

double CapNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - s_capT0).count(); }

void CapPush(std::vector<int16_t>& ring, size_t& pos, bool& full, const int16_t* lr, size_t frames)
{
    if (ring.empty() || frames == 0) return;
    for (size_t i = 0; i < frames * 2; i++)
    {
        ring[pos++] = lr[i];
        if (pos == ring.size()) { pos = 0; full = true; }
    }
}

void CapEvent(std::string text)
{
    LOG_INFO("audio: {}", text);
    s_capEvents.push_back(std::format("{:9.3f} s  {}", CapNow(), text));
    if (s_capEvents.size() > 400) s_capEvents.erase(s_capEvents.begin(), s_capEvents.begin() + 100);
}

bool WriteWav(const std::filesystem::path& p, const std::vector<int16_t>& ring, size_t pos, bool full, uint32_t rate)
{
    std::vector<int16_t> pcm;
    if (full) { pcm.assign(ring.begin() + pos, ring.end()); pcm.insert(pcm.end(), ring.begin(), ring.begin() + pos); }
    else pcm.assign(ring.begin(), ring.begin() + pos);
    FILE* f = fopen(p.string().c_str(), "wb");
    if (!f) return false;
    uint32_t data = (uint32_t)(pcm.size() * 2), riff = 36 + data, fmtLen = 16, byteRate = rate * 4;
    uint16_t pcmFmt = 1, ch = 2, align = 4, bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmtLen, 4, 1, f);
    fwrite(&pcmFmt, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&byteRate, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fwrite(pcm.data(), 2, pcm.size(), f);
    fclose(f);
    return true;
}

void CapSave(uint32_t rate)
{
    time_t t = time(nullptr);
    tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &lt);
#ifdef __ANDROID__
    // the drop folder: USB and "adb pull" reach it, the data folder they do not
    std::filesystem::path base = Host_DropFolder();
    if (base.empty()) base = g_appRoot.empty() ? std::filesystem::path(".") : std::filesystem::path(g_appRoot);
    std::filesystem::path dir = base / "audio_captures" / stamp;
#else
    std::filesystem::path dir = (g_appRoot.empty() ? std::filesystem::path(".") : std::filesystem::path((const char8_t*)g_appRoot.c_str())) / "audio_captures" / stamp;
#endif
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    bool ok = WriteWav(dir / "game.wav", s_capGame, s_capGamePos, s_capGameFull, rate) &&
              WriteWav(dir / "played.wav", s_capPlayed, s_capPlayedPos, s_capPlayedFull, rate);
    if (FILE* f = fopen((dir / "events.txt").string().c_str(), "w"))
    {
        fprintf(f, "saved at %.3f s; %u Hz; underruns and drops (times since the game started):\n", CapNow(), rate);
        for (auto& e : s_capEvents) fprintf(f, "%s\n", e.c_str());
        fclose(f);
    }
    s_capLastDir = dir.make_preferred().string();
    if (ok) LOG_INFO("audio: saved the last {} s of sound to {}", kCaptureSeconds, s_capLastDir);
    else LOG_WARN("audio: could not save the sound capture to {}", s_capLastDir);
}
}   // namespace

void AudioOut_RequestCapture() { s_capRequest = true; }
std::string AudioOut_LastCapture() { return s_capLastDir; }

// ---------------------------------------------------------------- output device
// The setting stores the name of the device, because the device IDs of SDL change between
// sessions. A change of the setting or of the connected devices increments s_deviceGen. Each
// stream then finds the device again on its own thread, and opens it only if it is a different
// device. SDL moves the streams when the default device of the system changes.
namespace
{
std::mutex s_deviceMutex;
std::string s_wantDevice;              // "" = system default
std::atomic<int> s_deviceGen{ 1 };
}

std::vector<std::string> AudioOut_ListDevices()
{
    std::vector<std::string> out;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) return out;   // the launcher, before the game
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n))
    {
        for (int i = 0; i < n; i++)
            if (const char* name = SDL_GetAudioDeviceName(ids[i])) out.push_back(name);
        SDL_free(ids);
    }
    return out;
}

void AudioOut_SetDevice(const std::string& name)
{
    {
        std::lock_guard lk(s_deviceMutex);
        if (s_wantDevice == name) return;
        s_wantDevice = name;
    }
    s_deviceGen++;
}

void AudioOut_DevicesChanged()
{
    std::lock_guard lk(s_deviceMutex);
    if (!s_wantDevice.empty()) s_deviceGen++;   // the default needs nothing: SDL follows it
}

// The device to play on now: the chosen one if it is connected, else the default.
static SDL_AudioDeviceID ChosenDevice()
{
    std::string want;
    {
        std::lock_guard lk(s_deviceMutex);
        want = s_wantDevice;
    }
    if (want.empty()) return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    SDL_AudioDeviceID found = 0;
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n))
    {
        for (int i = 0; i < n && !found; i++)
            if (const char* name = SDL_GetAudioDeviceName(ids[i]); name && want == name) found = ids[i];
        SDL_free(ids);
    }
    if (found) return found;
    LOG_WARN("audio: \"{}\" is not connected; playing on the default device", want);
    return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
}

// One output stream and the device it plays on. Update() is called by the thread that owns
// the stream before each block: it reopens the stream when the device to use has changed.
struct OutStream
{
    SDL_AudioStream* stream = nullptr;
    SDL_AudioDeviceID device = 0;
    int gen = 0;
};

static SDL_AudioStream* OpenStream(SDL_AudioDeviceID device, int channels, uint32_t rate);

// true if the stream is (still) open
static bool UpdateStream(OutStream& o, int channels, uint32_t rate, bool reopen)
{
    const int gen = s_deviceGen;
    if (o.stream && !reopen && o.gen == gen) return true;
    if (o.stream && !reopen && o.gen != gen)
    {
        o.gen = gen;
        SDL_AudioDeviceID d = ChosenDevice();
        if (d == o.device) return true;   // the same device: keep playing
        LOG_INFO("audio: moving to another output device");
        o.device = d;
    }
    else
    {
        o.gen = gen;
        o.device = ChosenDevice();
    }
    if (o.stream) SDL_DestroyAudioStream(o.stream);
    o.stream = OpenStream(o.device, channels, rate);
    return o.stream != nullptr;
}

static SDL_AudioStream* OpenStream(SDL_AudioDeviceID device, int channels, uint32_t rate)
{
    SDL_AudioSpec spec{ SDL_AUDIO_S16, channels, (int)rate };
    SDL_AudioStream* st = SDL_OpenAudioDeviceStream(device, &spec, nullptr, nullptr);
    if (!st && device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)
    {
        LOG_WARN("SDL audio: cannot open the chosen device ({}); using the default", SDL_GetError());
        st = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    }
    if (!st)
    {
        LOG_ERROR("SDL audio: cannot open a {} Hz stream: {}", rate, SDL_GetError());
        return nullptr;
    }
    SDL_AudioSpec dev{};
    int devFrames = 0;
    if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(st), &dev, &devFrames))
    {
        const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(st));
        LOG_INFO("audio device: {} ({} channels, {} Hz, {} frames); stream {} channels {} Hz", name ? name : "?", dev.channels,
                 dev.freq, devFrames, channels, rate);
    }
    if (g_audioMute) SDL_SetAudioStreamGain(st, 0.0f);
    SDL_ResumeAudioStreamDevice(st);
    return st;
}

void AudioOut_Init()
{
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        LOG_ERROR("SDL audio init failed ({}); audio disabled", SDL_GetError());
        return;
    }
    s_ok = true;
    AudioOut_SetDevice(g_config.audioDevice);
    LOG_INFO("SDL audio ({}) initialised{}", SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?",
             g_audioMute ? " (muted)" : "");
}

void AudioOut_PushDSP(const uint8_t* data, uint32_t bytes, uint32_t sampleRate)
{
    if (!s_ok) return;
    static OutStream out;
    const bool newRate = s_rate != sampleRate;
    UpdateStream(out, 2, sampleRate, newRate);
    s_stream = out.stream;
    if (newRate)
    {
        s_rate = sampleRate;
        s_staging.clear();
        s_capGame.assign((size_t)sampleRate * kCaptureSeconds * 2, 0);
        s_capPlayed.assign((size_t)sampleRate * kCaptureSeconds * 2, 0);
        s_capGamePos = s_capPlayedPos = 0;
        s_capGameFull = s_capPlayedFull = false;
    }
    if (!s_stream) return;
    g_audioVolume = std::clamp(g_config.masterVolume, 0, 100) * 0.01f;   // F1 > Audio > Master volume (live)
    const bool swap = g_config.audioSwap;   // F1 > Audio > Swap left and right (live)
    uint32_t frames = bytes / 4;
    g_audioFrames += frames;
    // DMA data is big-endian, right channel first
    for (uint32_t i = 0; i < frames; i++)
    {
        int16_t r = (int16_t)((data[4 * i] << 8) | data[4 * i + 1]);
        int16_t l = (int16_t)((data[4 * i + 2] << 8) | data[4 * i + 3]);
        g_audioPeak = std::max(g_audioPeak, std::max(std::abs((int)l), std::abs((int)r)));
        s_staging.push_back((int16_t)((swap ? r : l) * g_audioVolume));
        s_staging.push_back((int16_t)((swap ? l : r) * g_audioVolume));
        int16_t lr[2] = { l, r };
        if (g_audioDump) fwrite(lr, 2, 2, g_audioDump);
        CapPush(s_capGame, s_capGamePos, s_capGameFull, lr, 1);
    }
    // test aid: BKR_AUDIO_CAPTURE_AFTER=<s> saves a capture once, after that many seconds of sound
    static double captureAfter = [] { const char* e = getenv("BKR_AUDIO_CAPTURE_AFTER"); return e ? atof(e) : -1.0; }();
    if (captureAfter > 0 && g_audioFrames >= (uint64_t)(captureAfter * sampleRate)) { captureAfter = -1; s_capRequest = true; }
    if (s_capRequest.exchange(false)) CapSave(sampleRate);
    uint32_t batch = sampleRate / BATCH_FRAMES_PER_SEC_DIV;
    if (s_staging.size() / 2 < batch) return;

    int queuedFrames = SDL_GetAudioStreamQueued(s_stream) / 4;
    if (queuedFrames <= 0)
    {
        // ran dry: rebuild a 30 ms cushion before resuming so jitter is absorbed
        if (s_staging.size() / 2 < batch * 3) return;
        g_audioUnderruns++;
        if (s_capPlayedPos || s_capPlayedFull)   // not the start of the sound
            CapEvent("underrun (the device ran out of sound; resuming after a 30 ms cushion)");
    }
    if ((uint32_t)queuedFrames > batch * MAX_QUEUED_BATCHES)
    {
        g_audioDrops++;   // too much latency: drop this batch
        CapEvent(std::format("dropped {} ms (more than {} ms queued)", s_staging.size() / 2 * 1000 / sampleRate,
                             batch * MAX_QUEUED_BATCHES * 1000 / sampleRate));
        s_staging.clear();
        return;
    }
    SDL_PutAudioStreamData(s_stream, s_staging.data(), (int)(s_staging.size() * sizeof(int16_t)));
    CapPush(s_capPlayed, s_capPlayedPos, s_capPlayedFull, s_staging.data(), s_staging.size() / 2);
    s_staging.clear();
}

// ---------------------------------------------------------------- Wii Remote speakers
// The SDK configures the speaker for 4-bit ADPCM at 12 MHz / 2000 = 6000 Hz.
static constexpr uint32_t SPEAKER_RATE = 6000;
float g_speakerVolume = 0.6f;   // the remote speaker is quieter than the TV
static OutStream s_spkOut[4];
static std::vector<int16_t> s_spkStaging[4];

void AudioOut_PushSpeaker(int chan, const int16_t* pcm, uint32_t samples)
{
    if (!s_ok || chan < 0 || chan > 3) return;
    if (!UpdateStream(s_spkOut[chan], 1, SPEAKER_RATE, false)) return;
    SDL_AudioStream* spk = s_spkOut[chan].stream;
    if (g_audioDump)
    {
        static FILE* f = fopen("speaker_dump.raw", "wb");
        if (f) { fwrite(pcm, 2, samples, f); fflush(f); }
    }
    auto& st = s_spkStaging[chan];
    for (uint32_t i = 0; i < samples; i++) st.push_back((int16_t)(pcm[i] * g_speakerVolume * g_audioVolume));
    if (st.size() < SPEAKER_RATE / 50) return;   // 20 ms batches
    if (SDL_GetAudioStreamQueued(spk) / 2 > (int)(SPEAKER_RATE / 50 * 6))
    {
        st.clear();
        return;
    }
    SDL_PutAudioStreamData(spk, st.data(), (int)(st.size() * sizeof(int16_t)));
    st.clear();
}
