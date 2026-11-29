// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "i18n.hpp"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <version>

namespace gh::i18n {

namespace {

struct SvHash {
    using is_transparent = void;
    size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
};
using Table = std::unordered_map<std::string, std::string, SvHash, std::equal_to<>>;

Table g_table;
std::string g_current = "en";

// A text looked up as it is, with no copy, where the library can (C++20's
// lookup by string_view; GCC 11 on). Older ones - GCC 10, which builds the
// Windows Vista/7 version - look it up through a std::string.
#if defined(__cpp_lib_generic_unordered_lookup) && __cpp_lib_generic_unordered_lookup >= 201811L && !defined(GH_NO_GENERIC_LOOKUP)
Table::const_iterator lookup(std::string_view s) { return g_table.find(s); }
#else
Table::const_iterator lookup(std::string_view s) { return g_table.find(std::string(s)); }
#endif
int g_untranslated = 0;  // Untranslated guards alive (the drawing thread's)

std::string unescape(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char c = s[++i];
            o += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        } else {
            o += s[i];
        }
    }
    return o;
}

}  // namespace

const std::vector<Language>& languages() {
    static const std::vector<Language> all = {
        {"en", "English"}, {"pt", "Portugu\xC3\xAAs"}, {"es", "Espa\xC3\xB1ol"},
        {"fr", "Fran\xC3\xA7" "ais"}, {"de", "Deutsch"}, {"it", "Italiano"},
    };
    return all;
}

std::string languageCode(std::string_view locale) {
    std::string l;
    for (char c : locale) {
        if (c == '-' || c == '_' || c == '.' || c == '@') break;
        l += char(std::tolower((unsigned char)c));
    }
    static const std::pair<const char*, const char*> names[] = {{"english", "en"},  {"portuguese", "pt"}, {"spanish", "es"},
                                                               {"french", "fr"},   {"german", "de"},     {"italian", "it"},
                                                               {"portugues", "pt"}, {"espanol", "es"}};
    for (const auto& [name, code] : names)
        if (l == name) return code;
    if (l.size() == 2 || l.size() == 3) return l;
    return "";
}

bool parseTable(std::string_view text, std::vector<std::pair<std::string, std::string>>& out) {
    out.clear();
    size_t at = 0;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) at = 3;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] == '#') continue;
        const size_t tab = line.find('\t');
        if (tab == std::string_view::npos || tab == 0) continue;
        std::string_view to = line.substr(tab + 1);
        while (!to.empty() && to.front() == '\t') to.remove_prefix(1);  // tabs to line the columns up
        if (to.empty()) continue;
        out.emplace_back(unescape(line.substr(0, tab)), unescape(to));
    }
    return true;
}

void setLanguage(const std::string& setting, const std::string& deviceCode, const std::string& assetsDir) {
    std::string want = setting.empty() || setting == "auto" ? languageCode(deviceCode) : languageCode(setting);
    bool known = false;
    for (const Language& l : languages()) known = known || want == l.code;
    if (!known) want = "en";
    if (want == g_current && (want == "en" || !g_table.empty())) return;
    g_table.clear();
    g_current = "en";
    if (want == "en") return;
    std::ifstream f(assetsDir + "lang/" + want + ".txt", std::ios::binary);
    if (!f) return;
    std::stringstream ss;
    ss << f.rdbuf();
    std::vector<std::pair<std::string, std::string>> rows;
    parseTable(ss.str(), rows);
    g_table.reserve(rows.size());
    for (auto& [from, to] : rows) g_table.emplace(std::move(from), std::move(to));
    g_current = want;
}

Untranslated::Untranslated() { ++g_untranslated; }
Untranslated::~Untranslated() { --g_untranslated; }

const std::string& current() { return g_current; }

std::string_view tr(std::string_view english) {
    if (g_table.empty() || english.empty()) return english;
    const auto it = lookup(english);
    return it == g_table.end() ? english : std::string_view(it->second);
}

std::string trText(std::string_view s) {
    if (g_table.empty() || s.empty() || g_untranslated) return std::string(s);
    if (const auto it = lookup(s); it != g_table.end()) return it->second;
    auto piece = [&](std::string_view p) -> std::string {
        if (const auto it = lookup(p); it != g_table.end()) return it->second;
        return std::string(p);
    };
    std::string out;
    bool changed = false;
    // "Results: Bopeebo": the part up to ": " (the name after it stays).
    if (const size_t colon = s.find(": "); colon != std::string_view::npos) {
        const std::string_view head = s.substr(0, colon + 2);
        if (const auto it = lookup(head); it != g_table.end() && s.find_first_of("0123456789") == std::string_view::npos)
            return it->second + std::string(s.substr(colon + 2));
    }
    // The runs between digits.
    size_t i = 0;
    while (i < s.size()) {
        size_t j = i;
        const bool digits = std::isdigit((unsigned char)s[i]) != 0;
        while (j < s.size() && (std::isdigit((unsigned char)s[j]) != 0) == digits) ++j;
        const std::string_view run = s.substr(i, j - i);
        if (digits || run.size() < 2) out += run;
        else {
            const std::string t = piece(run);
            changed = changed || t != run;
            out += t;
        }
        i = j;
    }
    return changed ? out : std::string(s);
}

const char* trf(const char* englishFormat) {
    if (g_table.empty() || !englishFormat) return englishFormat;
    const auto it = lookup(std::string_view(englishFormat));
    return it == g_table.end() ? englishFormat : it->second.c_str();
}

}  // namespace gh::i18n
