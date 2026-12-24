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
#include "miniz.h"
#include "mod_sync.hpp"
#include "sha256.hpp"
#include "vfs.hpp"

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
    return ext == ".mp3" || ext == ".ogg" || ext == ".wav" || ext == ".flac";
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

// The tracks of the mods list's PulseForge pack installed by MOD PACKS: a
// folder of mods/ named pulseforge... menu... (its zip read in place, issue
// #80, or unpacked), its tracks in it or in its assets/menu/ or menu/.
std::vector<std::string> installedPackTracks(const std::string& gameDir, std::string& folder) {
    if (gameDir.empty()) return {};
    std::string mods = gameDir;
    if (mods.back() != '/' && mods.back() != '\\') mods += '/';
    mods += "mods/";
    for (const vfs::Entry& e : vfs::list(mods)) {
        const std::string n = lower(e.name);
        if (!e.dir || n.find("pulseforge") == std::string::npos || n.find("menu") == std::string::npos) continue;
        for (const char* sub : {"", "assets/menu/", "menu/"}) {
            const std::string dir = mods + e.name + "/" + sub;
            std::vector<std::string> v;
            for (const vfs::Entry& f : vfs::list(dir))
                if (!f.dir && f.size > 1024 && audioName(f.name)) v.push_back(dir + f.name);  // an LFS pointer is smaller
            if (!v.empty()) {
                folder = dir;
                return v;  // vfs::list sorts them
            }
        }
    }
    return {};
}

size_t writeTo(void* opaque, mz_uint64, const void* buf, size_t n) {
    static_cast<std::ofstream*>(opaque)->write(static_cast<const char*>(buf), std::streamsize(n));
    return n;
}

FILE* openRead(const fs::path& p) {
#if defined(_WIN32)
    return _wfopen(p.wstring().c_str(), L"rb");
#else
    return std::fopen(p.c_str(), "rb");
#endif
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
    std::string folder;
    std::vector<std::string> v = installedPackTracks(gameDir, folder);
    if (found) *found = v.empty() ? std::string() : folder;
    return v;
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
             "watch-dogs-fixer-ambush-jury-rigged.mp3"},
            // The mods list's pack of them (the game's own mods release).
            std::string(modsync::kPacksUrl) + "GodsHand-mod-pulseforge-complete-menu-music.zip",
            "https://api.github.com/repos/deatuamae67-crypto/Gods-Hand-of-Principality-And-Demise/releases/tags/mods"};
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

uint64_t forgeReleaseAssetSize(std::string_view text, std::string_view name) {
    json::Document doc;
    if (name.empty() || !doc.parse(text) || doc.root().type != json::Type::Object) return 0;
    const json::Value* assets = doc.get(doc.root(), "assets");
    if (!assets || assets->type != json::Type::Array) return 0;
    for (size_t i = 0; i < doc.size(*assets); ++i) {
        const json::Value& a = doc.at(*assets, i);
        if (a.type != json::Type::Object || doc.strOr(doc.get(a, "name"), "") != name) continue;
        const double n = json::Document::num(doc.get(a, "size"), 0);
        return n >= 1 && n < 9.0e15 ? uint64_t(n) : 0;
    }
    return 0;
}

bool forgeTracksFromZip(const std::string& zipPath, const std::string& destDir, std::vector<std::string>& names,
                        const std::vector<std::string>& sha256, int& added, std::string& err, const std::atomic<bool>* stop) {
    constexpr uint64_t kMaxTrack = uint64_t(64) << 20;
    added = 0;
    std::error_code ec;
    const fs::path zp = pathOf(zipPath), dest = pathOf(destDir);
    FILE* f = openRead(zp);
    const uintmax_t zsize = fs::file_size(zp, ec);
    mz_zip_archive zip{};
    if (!f || ec || !mz_zip_reader_init_cfile(&zip, f, mz_uint64(zsize), 0)) {
        if (f) std::fclose(f);
        err = "the pack cannot be read";
        return false;
    }
    fs::create_directories(dest, ec);
    const mz_uint n = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < n && !(stop && stop->load()); ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory || !st.m_is_supported) continue;
        std::string name = st.m_filename;
        std::replace(name.begin(), name.end(), '\\', '/');
        const size_t slash = name.find_last_of('/');
        if (slash != std::string::npos) name = name.substr(slash + 1);
        if (!forgeSafeName(name) || st.m_uncomp_size <= 1024 || st.m_uncomp_size > kMaxTrack) continue;
        auto at = std::find(names.begin(), names.end(), name);
        if (at == names.end()) at = names.insert(names.end(), name);  // a track the list did not name
        const size_t k = size_t(at - names.begin());
        const fs::path out = dest / pathOf(name), got = dest / pathOf(name + ".got");
        if (fs::is_regular_file(out, ec) && !lfsPointer(out)) continue;  // there already
        std::ofstream o(got, std::ios::binary | std::ios::trunc);
        const bool ok = o && mz_zip_reader_extract_to_callback(&zip, i, writeTo, &o, 0);  // its CRC-32 checked
        o.close();
        std::string hex;
        if (!ok || !o || fs::file_size(got, ec) != st.m_uncomp_size || ec) {
            const bool written = bool(o);
            fs::remove(got, ec);
            err = name + (written ? std::string(": damaged in the pack") : ": cannot be saved in " + destDir);
            continue;
        }
        if (k < sha256.size() && !sha256[k].empty() && (!sha256File(textOf(got), hex) || hex != sha256[k])) {
            fs::remove(got, ec);
            err = name + ": the pack's file is not PulseForge's";
            continue;
        }
        fs::rename(got, out, ec);
        if (ec) {
            fs::remove(got, ec);
            err = name + ": cannot be saved in " + destDir;
            continue;
        }
        ++added;
    }
    mz_zip_reader_end(&zip);
    std::fclose(f);
    return true;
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
