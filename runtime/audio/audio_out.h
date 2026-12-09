#pragma once
#include <cstdint>

void AudioOut_Init();
// Big-endian interleaved stereo s16 samples as DMA'd by the AI.
void AudioOut_PushDSP(const uint8_t* data, uint32_t bytes, uint32_t sampleRate);
// Mono s16 PCM decoded from a Wii Remote speaker stream (one voice per remote).
void AudioOut_PushSpeaker(int chan, const int16_t* pcm, uint32_t samples);
#include <string>
#include <vector>
// Output devices (SDL's names) for F1 > Audio > Output device.
std::vector<std::string> AudioOut_ListDevices();
// Plays on the named device ("" = the system default, which follows the system's choice).
// The streams move at their next block, so this works while the game plays. Any thread.
void AudioOut_SetDevice(const std::string& name);
// A playback device was plugged in or removed (window thread): a chosen device that went away
// falls back to the default, and the sound goes back to it when it returns.
void AudioOut_DevicesChanged();
// Saves the last 20 s of sound (game output, what reached the device, underruns/drops) to
// audio_captures/<time>/ at the next audio block. F1 > Audio, or Ctrl+Shift+A.
void AudioOut_RequestCapture();
std::string AudioOut_LastCapture();   // the last capture's folder ("" if none)
