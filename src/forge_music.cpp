// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "forge_music.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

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
    char head[8] = {};
    if (FILE* f = std::fopen(textOf(p).c_str(), "rb")) {
        const size_t n = std::fread(head, 1, sizeof head, f);
        std::fclose(f);
        return n >= 7 && std::memcmp(head, "version", 7) == 0;
    }
    return true;
}

std::vector<std::string> tracksIn(const fs::path& dir) {
    std::error_code ec;
    for (const fs::path& d : {dir / "assets" / "menu", dir / "menu", dir}) {
        if (!fs::is_directory(d, ec)) continue;
        std::vector<std::string> v;
        for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = lower(textOf(it->path().extension()));
            if ((ext == ".mp3" || ext == ".ogg" || ext == ".wav") && !lfsPointer(it->path())) v.push_back(textOf(it->path()));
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

}  // namespace gh
