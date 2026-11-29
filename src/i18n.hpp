// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The game in other languages (issue #36): English, Portuguese, Spanish,
// French, German and Italian, or the device's own (Options > Language, Auto).
// Every text the game draws goes through gfx::text, gfx::measure and the
// Psych interface's text, which ask tr() for it: a translation table maps
// the English text to the language's (assets/lang/<code>.txt), so a text
// with no translation - a song's name, a mod's own words - stays as it is.
// Texts built with numbers in them translate their fixed parts (trf).
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace gh::i18n {

struct Language {
    const char* code;  // "pt"
    const char* name;  // in itself: "Português"
};
// English first, then the ones the game has tables for.
const std::vector<Language>& languages();

// The language to speak: "auto" follows the device's (deviceCode: "pt",
// "pt-BR", "es_ES"...), else a code from languages(); English when there is
// no table for it. Loads assets/lang/<code>.txt from assetsDir.
void setLanguage(const std::string& setting, const std::string& deviceCode, const std::string& assetsDir);
const std::string& current();  // "en", "pt", ...

// The text in the current language (the English itself when there is no
// translation). The view stays valid until the language changes.
std::string_view tr(std::string_view english);
// For texts with numbers: tr() of a printf format ("%s misses"), so the
// table holds the format and the numbers stay where the language puts them.
const char* trf(const char* englishFormat);
// What gfx::text draws: the whole text's translation, else - for texts put
// together with numbers or names ("Score: 1234 | Misses: 0", "Results:
// Bopeebo") - each fixed piece's: the runs between digits, and what comes
// up to a ": ".
std::string trText(std::string_view s);

// While one lives, gfx::text and gfx::measure show texts as they are: a script
// being edited, what the player types (a word of it could be a key).
class Untranslated {
public:
    Untranslated();
    ~Untranslated();
    Untranslated(const Untranslated&) = delete;
    Untranslated& operator=(const Untranslated&) = delete;
};

// A table's text ("English<TAB>Translation" a line, # comments, \n and \t
// escapes): for the tests and the loader.
bool parseTable(std::string_view text, std::vector<std::pair<std::string, std::string>>& out);

// "pt-BR", "pt_PT.UTF-8", "Portuguese" -> "pt"; "" when unknown.
std::string languageCode(std::string_view locale);

}  // namespace gh::i18n
