#pragma once

#include <initializer_list>
#include <string>

// Translations of the launcher and the settings (F1) into the game's languages: German, French,
// Spanish, Italian, Dutch and Japanese, following [System] language (English otherwise). The
// texts are in runtime/ui/translations.txt (embedded in the exe), keyed by the English text;
// they were made with AI, which the settings say next to the Language setting.
//
// TR("English text") returns the text in the current language, or the English text when there
// is no translation. A "##id" suffix (ImGui's hidden ID) is kept as it is, after the translated
// part. The returned pointer stays valid for the whole run. UI threads only.
const char* TR(const char* english);

// TR(english) with {0}, {1}, ... replaced by args. A translation can change their sequence. A
// placeholder without an argument stays in the text, so an incorrect translation cannot cause a
// crash.
std::string TRF(const char* english, std::initializer_list<std::string> args);

// The disclaimer shown under the Language setting (in the current language).
const char* I18n_Disclaimer();
