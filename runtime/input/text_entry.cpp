// Enters the name of the Sim with the PC keyboard (text_entry.h). The on-screen keyboard is a
// Flash screen (swf 0x0FEC306EF81EE78A), and UIKeyboard.lua controls it. The runtime calls the
// functions of the movie in the same way as UIEngineUtils:AptCallFunction in Lua
// (UIEngine_CallScreenFunction). The Lua binding at 0x80270000 first converts each argument with
// AptValue_FromString.
// - AddCharacter(c) adds a character. ASCII characters go in directly. The movie replaces an
//   argument "$KEY_<set>_<nn>$" with the text of that key from the string table. The runtime uses
//   this for accented letters, as the on-screen keys do (UIKeyboard:AddChar). The movie applies
//   the length limit, which is 12 for the name.
// - SubCharacter() deletes the last character.
// - To accept or cancel, the runtime does the same as the check mark and the X. setVar of the
//   movie stores String (from buildString) and Hit (0 or -1) in the Lua table of the screen and
//   wakes its Lua loop (UIEngine_SetVariable). A change of the table from Lua does not wake it.
// The sounds are the sounds of the on-screen buttons.
//
// The runtime accepts only characters that the on-screen keyboard can enter (the KEY_1 to KEY_4
// strings in the 33 language files of the three discs). Its accented letters are lower case, so an
// accented capital becomes a small letter. The font of the game draws all letters as capitals.
//
// If the language of the game is Japanese, Create-a-Sim opens a kana keyboard
// (UIKeyboardJapan.lua, a different swf). This code does not apply to it.
#include "text_entry.h"
#include "../game_addrs.h"
#include "../kernel/memory.h"
#include "../log.h"
#include "../ui/overlay.h"

#include <atomic>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <string>

std::string WorldChange_ScreenTagOf(const std::string& swf);   // kernel/world_change.cpp

namespace
{
constexpr const char* kKeyboardSwf = "0x0FEC306EF81EE78A";
constexpr size_t kMaxQueued = 64;   // more than the field holds; anything beyond is dropped

enum class Op { Add, Sub, Accept, Cancel };
struct Entry
{
    Op op;
    std::string text;   // for Add: the movie's argument
};

std::atomic<bool> s_active{ false };   // the keyboard screen is open (game thread)
std::atomic<bool> s_started{ false };  // window thread started SDL text input
std::mutex s_mutex;
std::deque<Entry> s_queue;

void Push(Op op, std::string text = {})
{
    std::lock_guard lk(s_mutex);
    if (s_queue.size() < kMaxQueued) s_queue.push_back({ op, std::move(text) });
}

// The non-ASCII letters on the game's keyboard, with the key that types them: the same set and
// position in every language file. They go in through the key, as the game's own keys add
// them; a raw byte works for some (e-acute) but e-diaeresis stopped the field from drawing.
// The pound and section signs are on different keys per language and are left out.
struct TokenKey
{
    char32_t lower, upper;   // upper 0: none
    const char* token;
};
constexpr TokenKey kTokenKeys[] = {
    { 0x00DF, 0x0000, "$KEY_3_22$" },   // sharp s
    { 0x00E0, 0x00C0, "$KEY_3_02$" },   // a with grave
    { 0x00E1, 0x00C1, "$KEY_3_03$" },   // a with acute
    { 0x00E2, 0x00C2, "$KEY_3_04$" },   // a with circumflex
    { 0x00E3, 0x00C3, "$KEY_4_37$" },   // a with tilde
    { 0x00E4, 0x00C4, "$KEY_3_01$" },   // a with diaeresis
    { 0x00E5, 0x00C5, "$KEY_4_22$" },   // a with ring above
    { 0x00E6, 0x00C6, "$KEY_3_05$" },   // ae
    { 0x00E7, 0x00C7, "$KEY_3_06$" },   // c with cedilla
    { 0x00E8, 0x00C8, "$KEY_3_08$" },   // e with grave
    { 0x00E9, 0x00C9, "$KEY_3_09$" },   // e with acute
    { 0x00EA, 0x00CA, "$KEY_3_10$" },   // e with circumflex
    { 0x00EB, 0x00CB, "$KEY_3_17$" },   // e with diaeresis
    { 0x00EC, 0x00CC, "$KEY_3_23$" },   // i with grave
    { 0x00ED, 0x00CD, "$KEY_3_24$" },   // i with acute
    { 0x00EE, 0x00CE, "$KEY_3_42$" },   // i with circumflex
    { 0x00EF, 0x00CF, "$KEY_3_32$" },   // i with diaeresis
    { 0x00F1, 0x00D1, "$KEY_3_25$" },   // n with tilde
    { 0x00F2, 0x00D2, "$KEY_3_27$" },   // o with grave
    { 0x00F3, 0x00D3, "$KEY_3_28$" },   // o with acute
    { 0x00F4, 0x00D4, "$KEY_3_44$" },   // o with circumflex
    { 0x00F5, 0x00D5, "$KEY_4_36$" },   // o with tilde
    { 0x00F6, 0x00D6, "$KEY_3_26$" },   // o with diaeresis
    { 0x00F8, 0x00D8, "$KEY_3_36$" },   // o with stroke
    { 0x00F9, 0x00D9, "$KEY_3_30$" },   // u with grave
    { 0x00FA, 0x00DA, "$KEY_3_31$" },   // u with acute
    { 0x00FB, 0x00DB, "$KEY_3_46$" },   // u with circumflex
    { 0x00FC, 0x00DC, "$KEY_3_29$" },   // u with diaeresis
    { 0x00FD, 0x00DD, "$KEY_4_09$" },   // y with acute
    { 0x0105, 0x0104, "$KEY_4_28$" },   // a with ogonek
    { 0x0107, 0x0106, "$KEY_4_29$" },   // c with acute
    { 0x010D, 0x010C, "$KEY_4_01$" },   // c with caron
    { 0x010F, 0x010E, "$KEY_4_02$" },   // d with caron
    { 0x0119, 0x0118, "$KEY_4_30$" },   // e with ogonek
    { 0x011B, 0x011A, "$KEY_4_03$" },   // e with caron
    { 0x0142, 0x0141, "$KEY_4_31$" },   // l with stroke
    { 0x0144, 0x0143, "$KEY_4_32$" },   // n with acute
    { 0x0148, 0x0147, "$KEY_4_04$" },   // n with caron
    { 0x0151, 0x0150, "$KEY_4_24$" },   // o with double acute
    { 0x0153, 0x0152, "$KEY_3_11$" },   // oe
    { 0x0159, 0x0158, "$KEY_4_05$" },   // r with caron
    { 0x015B, 0x015A, "$KEY_4_33$" },   // s with acute
    { 0x0161, 0x0160, "$KEY_4_06$" },   // s with caron
    { 0x0165, 0x0164, "$KEY_4_07$" },   // t with caron
    { 0x016F, 0x016E, "$KEY_4_08$" },   // u with ring above
    { 0x0171, 0x0170, "$KEY_4_25$" },   // u with double acute
    { 0x017A, 0x0179, "$KEY_4_34$" },   // z with acute
    { 0x017C, 0x017B, "$KEY_4_35$" },   // z with dot above
    { 0x017E, 0x017D, "$KEY_4_10$" },   // z with caron
};
// ASCII on the game's keyboard besides letters and digits (not $, which starts a key token, nor
// = [ \ ] `)
constexpr const char* kAsciiKeys = " !\"#%&'()*+,-./:;<>?@^_{|}~";

// The AddCharacter argument for a typed character, or "" when the game's keyboard has no such key.
std::string KeyFor(char32_t c)
{
    if ((c >= U'0' && c <= U'9') || (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z')) return std::string(1, (char)c);
    if (c < 0x80) return c && std::strchr(kAsciiKeys, (int)c) ? std::string(1, (char)c) : std::string();
    for (const TokenKey& k : kTokenKeys)
        if (c == k.lower || (k.upper && c == k.upper)) return k.token;
    return {};
}

// Queues each character of UTF-8 text that the game's keyboard can type.
void TypeText(const char* s)
{
    const unsigned char* p = (const unsigned char*)s;
    while (*p)
    {
        char32_t c;
        int n;
        if (*p < 0x80) c = *p, n = 1;
        else if ((*p & 0xE0) == 0xC0) c = *p & 0x1F, n = 2;
        else if ((*p & 0xF0) == 0xE0) c = *p & 0x0F, n = 3;
        else if ((*p & 0xF8) == 0xF0) c = *p & 0x07, n = 4;
        else { p++; continue; }
        int i = 1;
        for (; i < n && (p[i] & 0xC0) == 0x80; i++) c = (c << 6) | (p[i] & 0x3F);
        p += i;
        if (i < n) continue;   // cut short
        std::string key = KeyFor(c);
        if (!key.empty()) Push(Op::Add, std::move(key));
    }
}

// Calls a function of a loaded screen as Lua's UIEngineUtils:AptCallFunction does and returns
// its result text. Strings, the result buffer and the arguments go in a scratch area below the
// caller's stack pointer; the callees' frames start under it.
std::string CallScreen(PPCContext& ctx, uint8_t* base, const std::string& tag, const char* fn,
                       std::initializer_list<std::string> args)
{
    constexpr uint32_t kScratch = 1024, kResult = 256;
    uint32_t ui = Read32(GameAddr(GA::g_UIEngine));
    size_t need = 64 + kResult + tag.size() + std::strlen(fn) + 2;
    for (auto& a : args) need += a.size() + 4;
    if (!ui || args.size() > 3 || need > kScratch) return {};
    PPCContext saved = ctx;
    const uint32_t sp = (saved.r[1] - kScratch) & ~15u;
    uint32_t at = sp + 64;
    auto put = [&](const char* s, size_t n) {
        uint32_t a = at;
        std::memcpy(GuestPtr(a), s, n);
        GuestPtr(a)[n] = 0;
        at = (at + (uint32_t)n + 4) & ~3u;
        return a;
    };
    const uint32_t result = at;
    std::memset(GuestPtr(result), 0, kResult);
    at += kResult;
    const uint32_t fnAddr = put(fn, std::strlen(fn)), tagAddr = put(tag.data(), tag.size());
    uint32_t values[3] = {};
    uint32_t count = 0;
    for (auto& a : args)
    {
        uint32_t str = put(a.data(), a.size());
        ctx.r[1] = sp;
        ctx.r[3] = str;
        PPC_CALL_INDIRECT(GameAddr(GA::AptValue_FromString));
        values[count++] = ctx.r[3];
    }
    ctx.r[1] = sp;
    ctx.r[3] = ui;
    ctx.r[4] = fnAddr;
    ctx.r[5] = result;
    ctx.r[6] = tagAddr;
    ctx.r[7] = count;
    ctx.r[8] = values[0];
    ctx.r[9] = values[1];
    ctx.r[10] = values[2];
    PPC_CALL_INDIRECT(GameAddr(GA::UIEngine_CallScreenFunction));
    std::string out((const char*)GuestPtr(result), strnlen((const char*)GuestPtr(result), kResult - 1));
    ctx = saved;
    return out;
}
}

bool TextEntry_Active() { return s_active; }

bool TextEntry_HandleEvent(const SDL_Event& e)
{
    if (!s_active) return false;
    if (e.type == SDL_EVENT_TEXT_INPUT)
    {
        if (e.text.text) TypeText(e.text.text);
        return true;
    }
    if (e.type != SDL_EVENT_KEY_DOWN) return false;
    const SDL_Keymod mod = e.key.mod;
    if ((mod & SDL_KMOD_CTRL) && !(mod & (SDL_KMOD_ALT | SDL_KMOD_GUI)) && e.key.scancode == SDL_SCANCODE_V)
    {
        if (char* clip = SDL_GetClipboardText())   // paste
        {
            TypeText(clip);
            SDL_free(clip);
        }
        return true;
    }
    if (mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) return false;   // Alt+Enter: fullscreen
    switch (e.key.scancode)
    {
    case SDL_SCANCODE_BACKSPACE:
        Push(Op::Sub);   // repeats while held, like typing
        return true;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        if (!e.key.repeat) Push(Op::Accept);
        return true;
    case SDL_SCANCODE_ESCAPE:
        if (!e.key.repeat) Push(Op::Cancel);
        return true;
    default:
        return false;
    }
}

#ifdef __ANDROID__
// Android: text input shows the on-screen keyboard of the system, and these calls reach Java. So
// all of them are here, on the window thread. Text input is on in two cases:
// - A text field of the settings overlay wants text (Overlay_WantsTextInput): with the on-screen
//   keyboard.
// - The game's name screen is open: without the on-screen keyboard. The game's own keyboard takes
//   taps (the pointer and A), and a hardware keyboard still types.
// SDL_HINT_ENABLE_SCREEN_KEYBOARD tells SDL whether to show the on-screen keyboard. It must have
// the same value when text input stops, so that SDL also hides the keyboard that it showed.
void TextEntry_WindowTick(SDL_Window* win, bool active)
{
    enum class Mode { Off, Game, Overlay };
    static Mode s_mode = Mode::Off;
    SDL_Rect area{};
    const Mode want = Overlay_WantsTextInput(&area) ? Mode::Overlay : active && s_active ? Mode::Game : Mode::Off;
    if (want == s_mode) return;
    if (s_mode != Mode::Off)
    {
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, s_mode == Mode::Overlay ? "1" : "0");
        SDL_StopTextInput(win);
    }
    if (want != Mode::Off)
    {
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, want == Mode::Overlay ? "1" : "0");
        if (want == Mode::Overlay) SDL_SetTextInputArea(win, &area, 0);   // the field stays above the keyboard
        SDL_StartTextInput(win);
    }
    s_mode = want;
    s_started = want == Mode::Game;
}
#else
void TextEntry_WindowTick(SDL_Window* win, bool active)
{
    const bool want = active && s_active;
    if (want && !SDL_TextInputActive(win))
    {
        SDL_StartTextInput(win);
        s_started = true;
    }
    else if (!want && s_started)
    {
        if (!Overlay_IsOpen()) SDL_StopTextInput(win);   // the overlay uses it too
        s_started = false;
    }
}
#endif

void TextEntry_GameTick(PPCContext& ctx, uint8_t* base)
{
    static std::string s_tag;
    std::string tag = WorldChange_ScreenTagOf(kKeyboardSwf);
    if (tag != s_tag)
    {
        // a new keyboard (or none): nothing typed for an earlier one carries over
        std::lock_guard lk(s_mutex);
        s_queue.clear();
        s_tag = tag;
        s_active = !tag.empty();
    }
    if (tag.empty()) return;
    std::deque<Entry> todo;
    {
        std::lock_guard lk(s_mutex);
        todo.swap(s_queue);
    }
    // each does what the movie's own button does (its setVar calls, BKR_FADE_TRACE=1)
    auto sound = [&](const char* name) { CallScreen(ctx, base, tag, "PlaySound", { name }); };
    auto finish = [&](const char* hit) {
        std::string text = CallScreen(ctx, base, tag, "buildString", {});
        CallScreen(ctx, base, tag, "setVar", { "String", text });
        CallScreen(ctx, base, tag, "setVar", { "Hit", hit });
    };
    for (Entry& en : todo)
    {
        switch (en.op)
        {
        case Op::Add:   // a key
            sound("ui_generic_button");
            CallScreen(ctx, base, tag, "AddCharacter", { en.text });
            sound("ui_keyboard");
            break;
        case Op::Sub:   // the arrow
            sound("ui_generic_button");
            CallScreen(ctx, base, tag, "SubCharacter", {});
            break;
        case Op::Accept:   // the check mark
            sound("ui_generic_accept");
            sound("ui_okay");
            finish("0");
            return;   // the screen closes: anything typed after Enter is dropped
        case Op::Cancel:   // the X
            sound("ui_generic_cancel");
            sound("ui_cancel");
            finish("-1");
            return;
        }
    }
}
