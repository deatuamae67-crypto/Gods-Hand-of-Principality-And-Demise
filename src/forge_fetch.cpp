// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "forge_fetch.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#include "net.hpp"
#include "sha256.hpp"

namespace gh {

namespace fs = std::filesystem;

struct ForgeFetch::Shared {
    mutable std::mutex m;
    std::string error;
    std::atomic<bool> running{false};
    std::atomic<bool> stop{false};
    std::atomic<int> ready{0};
    std::atomic<int> total{0};
    std::atomic<bool> packNow{false};  // the mods list's pack being downloaded
    net::Transfer xfer;                // its download: stopped with `stop`
    int streams = 8;                   // its connections at once (Options > Download connections)
    void fail(const std::string& e) {
        std::lock_guard<std::mutex> lk(m);
        error = e;
    }
};

namespace {

fs::path pathOf(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string textOf(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string readSmall(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::string s;
    char buf[1025];
    in.read(buf, sizeof buf);
    s.assign(buf, size_t(in.gcount()));
    return s;
}

// A track already in place: a whole file, not a pointer left by a copy without its media.
bool haveTrack(const fs::path& p) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    std::string sha;
    uint64_t size = 0;
    return fs::file_size(p, ec) > 1024 || !parseLfsPointer(readSmall(p), sha, size);
}

void fetchAll(ForgeFetch::Shared& sh, const std::string& gameDir, const fs::path& dest, const ForgeSource& src) {
    const net::Http http(gameDir);
    if (!http.available()) {
        sh.fail("no way to download here (curl was not found)");
        return;
    }
    std::error_code ec;
    fs::create_directories(dest, ec);
    std::string text, err;
    std::vector<std::string> names;
    if (!src.list.empty() && http.getText(src.list, textOf(dest / ".tracks.json"), text, err)) names = forgeNamesFromListing(text);
    if (names.empty())  // GitHub's listing refused (its hourly limit): the tracks known to be there
        for (const std::string& n : src.known)
            if (forgeSafeName(n)) names.push_back(n);
    err.clear();
    if (names.empty()) {
        sh.fail("PulseForge's track list names no tracks");
        return;
    }
    sh.total = int(names.size());
    // Tracks missing: the mods list's PulseForge pack first, all of them in one
    // download (the same files: checked against PulseForge's LFS pointers when
    // its repository gives them), and PulseForge's repository for any the
    // pack does not have.
    bool missing = false;
    for (const std::string& name : names)
        if (!haveTrack(dest / pathOf(name))) missing = true;
    bool packTried = false;
    if (missing && !src.pack.empty()) {
        packTried = true;
        std::vector<std::string> sha(names.size());
        for (size_t i = 0; i < names.size() && !sh.stop; ++i) {
            if (haveTrack(dest / pathOf(names[i]))) continue;
            std::string ptr, e;
            uint64_t size = 0;
            // Its first 1 KB: a pointer is smaller (and a track committed as it is, not an LFS file, is not fetched whole).
            if (http.getText(src.raw + urlEscapeName(names[i]), textOf(dest / pathOf(names[i] + ".ptr")), ptr, e, "0-1023") &&
                !parseLfsPointer(ptr, sha[i], size))
                sha[i].clear();
            if (!e.empty() && net::lastingError(e)) break;  // the repository refuses: the pack's CRC-32s alone
        }
        const std::string packName = src.pack.substr(src.pack.find_last_of('/') + 1);
        uint64_t packSize = 0;
        std::string rel, e;
        if (!src.release.empty() && http.getText(src.release, textOf(dest / ".release.json"), rel, e))
            packSize = forgeReleaseAssetSize(rel, packName);
        const fs::path pack = dest / ".pack.zip";
        std::string perr;
        sh.packNow = true;
        const bool got = !sh.stop && (packSize ? http.getParallel(src.pack, textOf(pack), packSize, perr, &sh.xfer, sh.streams, 60)
                                               : http.getPatient(src.pack, textOf(pack), perr, &sh.xfer, 60));
        sh.packNow = false;
        if (sh.stop) return;  // what came stays for the next try
        if (got) {
            int added = 0;
            std::vector<std::string> all = names;
            if (forgeTracksFromZip(textOf(pack), textOf(dest), all, sha, added, perr, &sh.stop)) {
                names = all;
                sh.total = int(names.size());
            }
            fs::remove(pack, ec);
            net::Http::removeParts(textOf(pack));
            if (!perr.empty()) sh.fail(perr);
        } else {
            sh.fail("the mods list's PulseForge pack: " + perr);
        }
    }
    int refused = 0;  // tracks the server would not give (not found: the repository private or gone)
    for (const std::string& name : names) {
        if (sh.stop) return;
        const fs::path out = dest / pathOf(name);
        if (haveTrack(out)) {
            ++sh.ready;
            continue;
        }
        // The file as committed: a Git LFS pointer, whose object the media
        // server gives, or (should the tracks stop being LFS files) the track.
        // Neither name ends in .mp3/.ogg/.wav, so nothing half-done is played.
        const fs::path raw = dest / pathOf(name + ".raw"), got = dest / pathOf(name + ".got");
        if (!http.getPatient(src.raw + urlEscapeName(name), textOf(raw), err, nullptr, 60)) {
            if (net::lastingError(err) && err != "cancelled") ++refused;
            sh.fail(name + ": " + err);
            continue;
        }
        std::string sha;
        uint64_t size = 0;
        if (fs::file_size(raw, ec) <= 1024 && parseLfsPointer(readSmall(raw), sha, size)) {
            fs::remove(raw, ec);
            if (sh.stop) return;
            // Through several connections at once (issue #205), tried again after a cut.
            if (!http.getParallel(src.media + urlEscapeName(name), textOf(got), size, err, nullptr, 8, 60)) {
                sh.fail(name + ": " + err);
                continue;
            }
            std::string hex;
            if (fs::file_size(got, ec) != size || ec || !sha256File(textOf(got), hex) || hex != sha) {
                fs::remove(got, ec);
                sh.fail(name + ": the download does not match PulseForge's file");
                continue;
            }
        } else {
            fs::rename(raw, got, ec);
            if (ec) {
                sh.fail(name + ": cannot be saved in " + textOf(dest));
                continue;
            }
        }
        fs::rename(got, out, ec);
        if (ec) {
            fs::remove(got, ec);
            sh.fail(name + ": cannot be saved in " + textOf(dest));
            continue;
        }
        ++sh.ready;
    }
    // Not one track given (issue #207: the repository was made private): said plainly.
    if (sh.ready.load() == 0 && refused == int(names.size()))
        sh.fail(packTried ? "Neither the mods list's PulseForge pack nor PulseForge's GitHub repository can be reached. Its menu "
                            "tracks can be put by hand in the data folder's pulseforge/assets/menu/."
                          : "PulseForge's GitHub repository cannot be reached (it is private or gone). Its menu tracks can be put "
                            "by hand in the data folder's pulseforge/assets/menu/.");
    else if (sh.ready.load() == int(names.size()))
        sh.fail("");  // all of them in: what failed on the way (the repository's LFS files) does not matter
}

}  // namespace

ForgeFetch::~ForgeFetch() {
    if (!thread_.joinable()) return;
    if (sh_ && sh_->running.load()) {  // closing mid-download: the thread keeps what it shares and ends after its file
        sh_->stop = true;
        sh_->xfer.stop = true;  // the pack's download too, what came kept for the next start
        thread_.detach();
    } else {
        thread_.join();
    }
}

void ForgeFetch::start(const std::string& gameDir, const std::string& destDir, const ForgeSource& src, int streams) {
    if (sh_ && !(sh_->stop.load() && !sh_->running.load())) return;
    wait();
    sh_ = std::make_shared<Shared>();
    sh_->running = true;
    sh_->streams = std::clamp(streams, 1, 16);
    std::shared_ptr<Shared> sh = sh_;
    thread_ = std::thread([sh, gameDir, destDir, src] {
        fetchAll(*sh, gameDir, pathOf(destDir), src);
        sh->running = false;
    });
}

void ForgeFetch::cancel() {
    if (!sh_) return;
    sh_->stop = true;
    sh_->xfer.stop = true;
}

int ForgeFetch::packPercent() const {
    if (!sh_ || !sh_->packNow.load()) return -1;
    const uint64_t total = sh_->xfer.total.load(), done = sh_->xfer.done.load();
    return total ? int(std::min<uint64_t>(100, done * 100 / total)) : 0;
}

bool ForgeFetch::cancelled() const { return sh_ && sh_->stop.load(); }
bool ForgeFetch::busy() const { return sh_ && sh_->running.load(); }
int ForgeFetch::ready() const { return sh_ ? sh_->ready.load() : 0; }
int ForgeFetch::total() const { return sh_ ? sh_->total.load() : 0; }

std::string ForgeFetch::error() const {
    if (!sh_) return {};
    std::lock_guard<std::mutex> lk(sh_->m);
    return sh_->error;
}

void ForgeFetch::wait() {
    if (thread_.joinable()) thread_.join();
}

}  // namespace gh
