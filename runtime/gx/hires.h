#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

struct ID3D11ShaderResourceView;

// Dolphin-compatible custom texture packs: files named
//   tex1_<w>x<h>[_m]_<xxh64 of data>[_<xxh64 of used palette>|_$]_<fmt>.png/.dds
// anywhere under <pack dir>/<game ID> (the layout of Dolphin's Load/Textures), e.g. R6QE69.
void HiRes_Init(const std::string& configuredDir);
bool HiRes_Enabled();

// Looks up a replacement for a texture about to be decoded. `data` covers the base
// level, `tlut` the 512-byte-aligned TMEM palette (CI formats). Returns an SRV with
// a reference owned by the caller, or nullptr.
ID3D11ShaderResourceView* HiRes_Find(const uint8_t* data, uint32_t dataSize, const uint8_t* tlut, uint32_t tlutSize,
                                     uint32_t fmt, uint32_t w, uint32_t h, bool mipmapped);

// The folder a new pack goes in (F1 > Graphics > Open texture pack folder): <pack dir>/<game ID>,
// where <pack dir> is texture_pack_dir or else "textures" next to the exe. Before the game
// is installed (launcher): <pack dir> itself.
std::filesystem::path HiRes_PackFolder();

// Writes every decoded texture as <exe>/dump/textures/<game ID>/<name>.png, each once: the
// --dump-textures option, or F1 > Graphics > Dump textures (this run only). Any thread.
extern std::atomic<bool> g_dumpTextures;
std::filesystem::path HiRes_DumpFolder();
void HiRes_Dump(const uint8_t* data, uint32_t dataSize, const uint8_t* tlut, uint32_t tlutSize, uint32_t fmt, uint32_t w, uint32_t h,
                bool mipmapped, const uint32_t* rgba);
