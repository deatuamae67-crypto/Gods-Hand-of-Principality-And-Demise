// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "forge_music.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

#include "json.hpp"

namespace gh {

namespace {

namespace fs = std::filesystem;

fs::path pathOf(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string textOf(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}
std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A Git LFS pointer ("version https://git-lfs.github.com/spec/v1"...) is a
// few lines of text standing where the track would be.
bool lfsPointer(const fs::path& p) {
    std::error_code ec;
    if (fs::file_size(p, ec) > 1024 || ec) return false;
    std::ifstream in(p, std::ios::binary);  // a path, so Windows opens any name
    if (!in) return true;
    char head[8] = {};
    in.read(head, sizeof head);
    return in.gcount() >= 7 && std::memcmp(head, "version", 7) == 0;
}

bool audioName(std::string_view name) {
    const size_t dot = name.rfind('.');
    if (dot == std::string_view::npos) return false;
    const std::string ext = lower(std::string(name.substr(dot)));
    return ext == ".mp3" || ext == ".ogg" || ext == ".wav";
}

std::vector<std::string> tracksIn(const fs::path& dir) {
    std::error_code ec;
    for (const fs::path& d : {dir / "assets" / "menu", dir / "menu", dir}) {
        if (!fs::is_directory(d, ec)) continue;
        std::vector<std::string> v;
        for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            if (audioName(textOf(it->path().filename())) && !lfsPointer(it->path())) v.push_back(textOf(it->path()));
        }
        if (!v.empty()) {
            std::sort(v.begin(), v.end());
            return v;
        }
    }
    return {};
}

// Folders named PulseForge... (a release unpacked: "PulseForge-1.0.0-windows")
// among `parent`'s.
void forgeFoldersIn(const fs::path& parent, std::vector<fs::path>& out) {
    std::error_code ec;
    std::vector<fs::path> found;
    for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec) && lower(textOf(it->path().filename())).find("pulseforge") != std::string::npos)
            found.push_back(it->path());
    std::sort(found.begin(), found.end());
    out.insert(out.end(), found.begin(), found.end());
}

}  // namespace

std::vector<std::string> findPulseForgeTracks(const std::string& chosen, const std::string& gameDir, const std::string& dataDir,
                                              std::string* found) {
    std::vector<fs::path> where;
    if (!chosen.empty()) where.push_back(pathOf(chosen));
    if (!gameDir.empty()) {
        const fs::path game = pathOf(gameDir);
        forgeFoldersIn(game, where);
        const fs::path parent = (game.has_filename() ? game : game.parent_path()).parent_path();
        if (!parent.empty()) forgeFoldersIn(parent, where);
    }
    if (!dataDir.empty()) where.push_back(pathOf(dataDir) / "pulseforge");
    for (const fs::path& w : where) {
        std::vector<std::string> v = tracksIn(w);
        if (v.empty()) continue;
        if (found) *found = textOf(w);
        return v;
    }
    if (found) found->clear();
    return {};
}

ForgeSource pulseForgeSource() {
    // PulseForge's repository (deatuamae67-crypto/Pulseforge-C--OSS), its main branch.
    const std::string repo = "deatuamae67-crypto/pulseforge-c--oss";
    // Its ten tracks ("the approved ten-track menu/background playlist").
    return {"https://api.github.com/repos/" + repo + "/contents/assets/menu?ref=main",
            "https://raw.githubusercontent.com/" + repo + "/main/assets/menu/",
            "https://media.githubusercontent.com/media/" + repo + "/main/assets/menu/",
            {"Life Letters.mp3", "Sending All My Love To You.mp3", "acceptable-in-the-80s-instrumental-low-quality.mp3",
             "grants-opus.mp3", "overlook-bombby-dj-javi26.mp3", "roy-orbison-i-drove-all-night-video.mp3",
             "rustie-attak-feat-danny-brown.mp3", "watch-dogs-bad-blood-ghosts-fixer-escape.mp3", "watch-dogs-chicago-chase.mp3",
             "watch-dogs-fixer-ambush-jury-rigged.mp3"}};
}

bool forgeSafeName(std::string_view name) {
    if (name.empty() || name.size() > 200 || name == "." || name == ".." || name.front() == '.' || name.back() == '.' ||
        name.back() == ' ')
        return false;
    for (const char c : name)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|')
            return false;
    return audioName(name);
}

std::vector<std::string> forgeNamesFromListing(std::string_view text) {
    json::Document doc;
    std::vector<std::string> v;
    if (!doc.parse(text) || doc.root().type != json::Type::Array) return v;
    const json::Value& arr = doc.root();
    for (size_t i = 0; i < doc.size(arr); ++i) {
        const json::Value& e = doc.at(arr, i);
        if (e.type != json::Type::Object || doc.strOr(doc.get(e, "type"), "") != "file") continue;
        const std::string name(doc.strOr(doc.get(e, "name"), ""));
        if (forgeSafeName(name) && std::find(v.begin(), v.end(), name) == v.end()) v.push_back(name);
    }
    return v;
}

bool parseLfsPointer(std::string_view text, std::string& sha256, uint64_t& size) {
    if (text.size() > 1024 || text.substr(0, 8) != "version ") return false;
    sha256.clear();
    size = 0;
    bool haveSize = false;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string_view::npos) e = text.size();
        std::string_view line = text.substr(p, e - p);
        p = e + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.substr(0, 11) == "oid sha256:") {
            const std::string_view hex = line.substr(11);
            if (hex.size() != 64) return false;
            for (const char c : hex) {
                if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
                sha256 += char(std::tolower(static_cast<unsigned char>(c)));
            }
        } else if (line.substr(0, 5) == "size ") {
            const std::string_view n = line.substr(5);
            if (n.empty() || n.size() > 19) return false;
            for (const char c : n) {
                if (c < '0' || c > '9') return false;
                size = size * 10 + uint64_t(c - '0');
            }
            haveSize = true;
        }
    }
    return sha256.size() == 64 && haveSize;
}

std::string urlEscapeName(std::string_view name) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    for (const char ch : name) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out += char(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

}  // namespace gh
