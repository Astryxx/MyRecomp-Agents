// Translations of the launcher and the settings (see i18n.h and translations.txt).
#include "i18n.h"
#include "../config.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

extern const unsigned char g_translationsText[];   // translations.txt (tools/embed_text.cmake)
extern const size_t g_translationsText_size;

namespace
{
// Columns in the order of g_config.language (config.cpp): japanese, english, german, french,
// spanish, italian, dutch.
constexpr int kLanguages = 7;
constexpr int kEnglish = 1;

int Column(std::string_view code)
{
    static const char* const codes[kLanguages] = { "ja", "en", "de", "fr", "es", "it", "nl" };
    for (int i = 0; i < kLanguages; i++)
        if (code == codes[i]) return i;
    return -1;
}

// "\n" in the file stands for a line break (the only escape)
std::string Unescape(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++)
    {
        if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') { out += '\n'; i++; }
        else out += s[i];
    }
    return out;
}

using Table = std::unordered_map<std::string, std::array<std::string, kLanguages>>;

// "@ English" starts an entry. "de Text" (language code, space, text) is a translation. Lines that
// start with '#' are comments.
Table Parse()
{
    Table t;
    std::string_view all((const char*)g_translationsText, g_translationsText_size);
    std::array<std::string, kLanguages>* cur = nullptr;
    size_t pos = 0;
    while (pos < all.size())
    {
        size_t end = all.find('\n', pos);
        if (end == std::string_view::npos) end = all.size();
        std::string_view line = all.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.size() >= 3 && line[0] == '\xEF' && line[1] == '\xBB' && line[2] == '\xBF') line.remove_prefix(3);   // BOM
        if (line.empty() || line[0] == '#') continue;
        if (line.size() > 2 && line[0] == '@' && line[1] == ' ')
            cur = &t[Unescape(line.substr(2))];
        else if (cur && line.size() > 3 && line[2] == ' ')
            if (int col = Column(line.substr(0, 2)); col >= 0) (*cur)[col] = Unescape(line.substr(3));
    }
    return t;
}

const Table& Translations()
{
    static const Table t = Parse();
    return t;
}

std::mutex s_mutex;
std::unordered_map<std::string, std::string> s_cache[kLanguages];   // never cleared: results stay valid
}   // namespace

const char* TR(const char* english)
{
    const int lang = std::clamp(g_config.language, 0, kLanguages - 1);
    if (!english || lang == kEnglish) return english;
    std::lock_guard lk(s_mutex);
    auto& cache = s_cache[lang];
    if (auto it = cache.find(english); it != cache.end()) return it->second.c_str();
    std::string_view s(english);
    const size_t id = s.find("##");
    const std::string key(s.substr(0, id));
    const Table& t = Translations();
    std::string out(english);
    if (auto e = t.find(key); e != t.end() && !e->second[lang].empty())
        out = e->second[lang] + (id == std::string_view::npos ? std::string() : std::string(s.substr(id)));
    return cache.emplace(english, std::move(out)).first->second.c_str();
}

std::string TRF(const char* english, std::initializer_list<std::string> args)
{
    const std::string_view s = TR(english);
    std::string out;
    out.reserve(s.size() + 64);
    for (size_t i = 0; i < s.size(); i++)
    {
        const size_t n = s[i] == '{' && i + 2 < s.size() && s[i + 2] == '}' ? (size_t)(s[i + 1] - '0') : 99;
        if (n < args.size())
        {
            out += *(args.begin() + n);
            i += 2;
        }
        else out += s[i];
    }
    return out;
}

const char* I18n_Disclaimer()
{
    return TR("AI made the translations of the launcher and this menu. They can contain errors.");
}
