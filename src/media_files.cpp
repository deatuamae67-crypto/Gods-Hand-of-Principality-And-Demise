// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "media_files.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace gh {

namespace {

namespace fs = std::filesystem;

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string pathStr(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}
std::string lowerExt(std::string_view name) {
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string_view::npos) name.remove_prefix(slash + 1);
    const size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) return {};
    std::string e(name.substr(dot));
    for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}
int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

MediaKind mediaKindOf(std::string_view name) {
    const std::string e = lowerExt(name);
    if (e.empty()) return MediaKind::None;
    for (const char* x : {".ogg", ".mp3", ".wav", ".flac", ".qoa", ".xm", ".mod"})
        if (e == x) return MediaKind::Audio;
    for (const char* x : {".m4a", ".m4b", ".aac", ".opus", ".oga", ".wma", ".aiff", ".aif", ".aifc", ".weba", ".mka", ".caf",
                          ".amr", ".awb", ".ac3", ".eac3", ".mp2", ".mpa", ".ape", ".wv", ".tta", ".spx", ".au", ".snd",
                          ".w64", ".dts", ".3ga"})
        if (e == x) return MediaKind::AudioConvert;
    for (const char* x : {".mpg", ".mpeg"})
        if (e == x) return MediaKind::Video;
    for (const char* x : {".mp4", ".webm", ".mov", ".mkv", ".avi", ".m4v", ".wmv", ".asf", ".flv", ".f4v", ".3gp", ".3g2",
                          ".ts", ".m2ts", ".mts", ".ogv", ".vob", ".mxf", ".divx"})
        if (e == x) return MediaKind::VideoConvert;
    return MediaKind::None;
}

std::string mediaExtFromBytes(const unsigned char* b, size_t n) {
    auto at = [&](size_t i, const char* s) {
        const size_t k = std::strlen(s);
        return n >= i + k && std::memcmp(b + i, s, k) == 0;
    };
    if (at(0, "OggS")) return ".ogg";
    if (at(0, "ID3")) return ".mp3";
    if (at(0, "RIFF") && at(8, "WAVE")) return ".wav";
    if (at(0, "RIFF") && at(8, "AVI ")) return ".avi";
    if (at(0, "fLaC")) return ".flac";
    if (at(0, "qoaf")) return ".qoa";
    if (at(0, "FORM") && (at(8, "AIFF") || at(8, "AIFC"))) return ".aiff";
    if (n >= 4 && b[0] == 0 && b[1] == 0 && b[2] == 1 && (b[3] == 0xBA || b[3] == 0xB3)) return ".mpg";  // MPEG-1 pack, sequence
    if (at(4, "ftyp")) return at(8, "M4A ") ? ".m4a" : ".mp4";
    if (n >= 4 && b[0] == 0x1A && b[1] == 0x45 && b[2] == 0xDF && b[3] == 0xA3) return ".webm";  // Matroska
    if (n >= 2 && b[0] == 0xFF && (b[1] & 0xF6) == 0xF0) return ".aac";  // ADTS: sync, layer 0
    if (n >= 2 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0 && (b[1] & 0x06) != 0) return ".mp3";  // an MPEG audio frame
    return {};
}

std::string mediaNameFromUrl(std::string_view url) {
    if (const size_t s = url.find("://"); s != std::string_view::npos) url.remove_prefix(s + 3);
    if (const size_t q = url.find_first_of("?#"); q != std::string_view::npos) url = url.substr(0, q);
    const size_t slash = url.rfind('/');
    if (slash == std::string_view::npos) return {};  // a server alone
    const std::string_view last = url.substr(slash + 1);
    std::string raw;
    for (size_t i = 0; i < last.size(); ++i) {
        if (last[i] == '%' && i + 2 < last.size() && hexDigit(last[i + 1]) >= 0 && hexDigit(last[i + 2]) >= 0) {
            raw += char(hexDigit(last[i + 1]) * 16 + hexDigit(last[i + 2]));
            i += 2;
        } else {
            raw += last[i];
        }
    }
    std::string out;
    for (const unsigned char c : raw) out += (c < 32 || c == 127 || std::strchr("<>:\"/\\|?*", c)) ? '_' : char(c);
    auto trimEnds = [&] {
        while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
        size_t f = 0;
        while (f < out.size() && (out[f] == '.' || out[f] == ' ')) ++f;
        out.erase(0, f);
    };
    trimEnds();
    if (out.size() > 120) {  // the extension kept, not cut inside a letter
        const std::string ext = lowerExt(out).size() <= 8 ? out.substr(out.size() - lowerExt(out).size()) : std::string();
        size_t keep = 120 - ext.size();
        while (keep > 0 && (static_cast<unsigned char>(out[keep]) & 0xC0) == 0x80) --keep;
        out = out.substr(0, keep) + ext;
        trimEnds();
    }
    // Names Windows keeps for itself (CON, NUL, COM1...), whatever follows the dot.
    std::string stem = out.substr(0, out.find('.'));
    for (char& c : stem) c = char(std::toupper(static_cast<unsigned char>(c)));
    static const char* const kReserved[] = {"CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
                                            "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    for (const char* r : kReserved)
        if (stem == r) out = "_" + out;
    return out;
}

std::vector<std::string> listMedia(const std::string& folder) {
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path root = toPath(folder);
    if (!fs::is_directory(root, ec)) return out;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (it.depth() > 2) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        const std::string p = pathStr(it->path());
        if (mediaKindOf(p) != MediaKind::None) out.push_back(p);
    }
    auto key = [](const std::string& s) {
        std::string k = s;
        for (char& c : k) c = char(std::tolower(static_cast<unsigned char>(c)));
        return k;
    };
    std::sort(out.begin(), out.end(), [&](const std::string& a, const std::string& b) {
        const std::string ka = key(a), kb = key(b);
        return ka != kb ? ka < kb : a < b;
    });
    return out;
}

std::string freeMediaPath(const std::string& folder, const std::string& name) {
    const fs::path dir = toPath(folder);
    std::error_code ec;
    fs::path p = dir / toPath(name);
    if (!fs::exists(p, ec)) return pathStr(p);
    const fs::path n = toPath(name);
    const std::string stem = pathStr(n.stem()), ext = pathStr(n.extension());
    for (int i = 2; i < 100000; ++i) {
        p = dir / toPath(stem + " (" + std::to_string(i) + ")" + ext);
        if (!fs::exists(p, ec)) break;
    }
    return pathStr(p);
}

std::string mediaClock(double seconds) {
    if (!(seconds >= 0)) seconds = 0;
    if (seconds > 359999999) seconds = 359999999;
    const long long t = (long long)seconds;
    char b[48];
    if (t >= 3600) std::snprintf(b, sizeof b, "%lld:%02lld:%02lld", t / 3600, (t / 60) % 60, t % 60);
    else std::snprintf(b, sizeof b, "%lld:%02lld", t / 60, t % 60);
    return b;
}

}  // namespace gh
