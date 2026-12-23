// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Mod packs screen (Freeplay: M): the packs published on the game's "mods"
// release, downloaded (the system's curl; on Android through Java), checked
// against the SHA-256 GitHub gives for them and installed with a record of
// their files (mod_sync.hpp). For the packs installed, what changed on the
// release since (issue #36): songs and files added, changed or removed, to
// install - or, once installed, to remove again - and the packs taken off
// the release, to remove.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "app.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "mod_sync.hpp"
#include "net.hpp"
#include "platform.hpp"
#include "pulseforge_ui.hpp"
#include "raylib.h"
#include "sha256.hpp"
#include "updater.hpp"

namespace gh {

namespace {
namespace fs = std::filesystem;
using gfx::Align;
using gfx::FontId;
using modsync::PackStatus;

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string sizeText(double bytes) {  // "426 MB"
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    int u = 0;
    while (bytes >= 1000 && u < 4) bytes /= 1000, ++u;
    char b[32];
    std::snprintf(b, sizeof b, u && bytes < 10 ? "%.1f %s" : "%.0f %s", bytes, units[u]);
    return b;
}

uint64_t fileSizeOf(const std::string& p) {
    std::error_code ec;
    const auto s = fs::file_size(toPath(p), ec);
    return ec ? 0 : uint64_t(s);
}

// Shared with the screen's job thread, which may outlive the screen (one
// that does not stop at once is left to end by itself: ~ModPacksState).
struct Shared {
    std::mutex m;
    std::string status;
    bool busy = false, done = false;
    // The download going on - its bytes, for the speed and the time left,
    // and its stop - null between downloads; its zip's name.
    std::shared_ptr<net::Transfer> transfer;
    std::string file;
    uint64_t jobBytes = 0, jobDone = 0;  // what the job downloads in all, and the downloads of it finished
    int pack = 0, packs = 0;             // the pack it is at (from 1), of how many
    // CANCEL: 1 this pack, 2 all of them (the screen closing too). A
    // download the player cancelled goes; one stopped by the screen closing
    // stays (keepParts), and goes on from there next time.
    std::atomic<int> cancel{0};
    std::atomic<bool> keepParts{false};
    std::atomic<int> streams{8};  // Options > Download connections (issue #205)
    // The job changed what is in mods/ (installed, undone, removed): the
    // songs are looked for again. A download cancelled or failed changed
    // nothing, and the screen goes on at once (issue #208).
    std::atomic<bool> changed{false};

    void setStatus(const std::string& s) {
        std::lock_guard<std::mutex> lk(m);
        status = s;
    }
    void stopDownload() {
        std::lock_guard<std::mutex> lk(m);
        if (!transfer) return;
        transfer->discard = !keepParts.load();  // the player's CANCEL: thrown away at once, not put together first
        transfer->stop = true;
    }
};

// The download going on, as the screen shows it.
struct Progress {
    bool downloading = false;
    std::string file;
    uint64_t done = 0, total = 0, jobDone = 0, jobBytes = 0;
    int pack = 0, packs = 0;
    int streams = 0, waiting = 0;  // connections at once; seconds trying again after the connection was lost
};

// "21 s", "4 min 05 s", "1 h 20 min": how long is left.
std::string timeLeft(double seconds) {
    const long long t = std::llround(std::max(0.0, seconds));
    if (t < 60) return TextFormat(i18n::trf("%d s"), int(t));
    if (t < 3600) return TextFormat(i18n::trf("%d min %02d s"), int(t / 60), int(t % 60));
    return TextFormat(i18n::trf("%d h %02d min"), int(t / 3600), int(t / 60 % 60));
}

// A pack's zip, downloaded and checked against what GitHub says of it. False
// with err "cancelled" when the job was cancelled (or its screen closed).
bool fetchZip(Shared& sh, const net::Http& http, const modsync::RemoteZip& z, const std::string& dest, std::string& err) {
    std::error_code ec;
    // A zip kept from the last install (mods/.installed/, dest's parent)
    // that is the release's own - its size and SHA-256 - is not
    // downloaded again: a pack that gains a part (the every-note pack's
    // second chart) fetches only that part.
    const std::string tail = "dl/" + z.name;
    if (z.size && !z.sha256.empty() && dest.size() > tail.size() && dest.compare(dest.size() - tail.size(), tail.size(), tail) == 0) {
        const std::string kept = dest.substr(0, dest.size() - tail.size()) + z.name;
        std::string have;
        if (fileSizeOf(kept) == z.size && sha256File(kept, have) && have == z.sha256) {
            fs::remove(toPath(dest), ec);
            ec.clear();
            fs::create_hard_link(toPath(kept), toPath(dest), ec);
            if (ec) {
                ec.clear();
                fs::copy_file(toPath(kept), toPath(dest), fs::copy_options::overwrite_existing, ec);
            }
            if (!ec) return true;
            ec.clear();
        }
    }
    // One a run before downloaded whole and did not install (the game
    // closed first): its size and SHA-256 tell.
    {
        std::string have;
        if (z.size && !z.sha256.empty() && fileSizeOf(dest) == z.size && sha256File(dest, have) && have == z.sha256) return true;
    }
    for (int pass = 0; pass < 2; ++pass) {
        // Pass 0 goes on from what an earlier download left (dest.part);
        // pass 1, once that turned out wrong, from the start.
        const bool goneOn = pass == 0 && net::Http::partBytes(dest) > 0;
        auto t = std::make_shared<net::Transfer>();
        t->total = z.size;
        t->done = net::Http::partBytes(dest);
        {
            std::lock_guard<std::mutex> lk(sh.m);
            sh.transfer = t;
            sh.file = z.name;
        }
        if (sh.cancel.load()) {  // cancelled just before it began
            t->discard = !sh.keepParts.load();
            t->stop = true;
        }
        // Through several connections at once, tried again when the
        // connection is lost until 3 minutes pass with nothing (issue #205).
        const bool got = http.getParallel(z.url, dest, z.size, err, t.get(), sh.streams.load(), 180);
        {
            std::lock_guard<std::mutex> lk(sh.m);
            sh.transfer.reset();
        }
        if (t->stop.load()) {
            err = "cancelled";
            if (!sh.keepParts.load()) net::Http::removeParts(dest);  // the player's CANCEL: nothing kept
            return false;
        }
        if (!got) return false;  // what came stays (dest.part): the next try goes on from there
        if (z.size && fileSizeOf(dest) != z.size) {
            err = "incomplete download";
        } else {
            sh.setStatus("Checking " + z.name + "...");
            std::string hex;
            if (z.sha256.empty() || (sha256File(dest, hex) && hex == z.sha256)) return true;
            err = "damaged download (its SHA-256 differs from GitHub's)";
        }
        fs::remove(toPath(dest), ec);
        if (!goneOn) return false;
        sh.setStatus("Downloading " + z.name + "...");
    }
    return false;
}

// Downloads each pack's zips and installs them, read inside them (2.9.1:
// nothing unpacked; a pack installed before gets its changes, and the
// last change can be removed again). A zip kept from the last install
// that is the release's own is not downloaded again. When the disk has
// no room for all the downloads, only the biggest are left out - the
// small ones are installed - and the pack stays changed until there is.
// CANCEL (2.9.2): the pack it is at is left out, and with "all" the packs
// after it too; the packs installed before it stay. Only the download it was
// at is lost (its .part); the pack's zips already downloaded whole stay in
// .installed/dl/, so trying again does not fetch them twice (they go after
// 7 days unused, dropOldDownloads).
void installPacks(const std::shared_ptr<Shared>& sh, const net::Http& http, const std::string& base,
                  const std::vector<PackStatus>& packs, bool update) {
    const std::string mods = base + "mods/", dl = mods + ".installed/dl/";
    // What the job downloads in all (each zip not kept already, by its size): for the time left.
    uint64_t jobBytes = 0;
    for (const PackStatus& p : packs)
        for (const modsync::RemoteZip& z : p.zips)
            if (!(z.size && (fileSizeOf(modsync::keptZipPath(mods, z.name)) == z.size || fileSizeOf(dl + z.name) == z.size)))
                jobBytes += z.size;  // nor one a cancelled try left whole in dl/
    {
        std::lock_guard<std::mutex> lk(sh->m);
        sh->jobBytes = jobBytes;
        sh->jobDone = 0;
        sh->pack = 0;
        sh->packs = int(packs.size());
    }
    auto lessToFetch = [&](uint64_t bytes) {
        std::lock_guard<std::mutex> lk(sh->m);
        sh->jobBytes -= std::min(sh->jobBytes, bytes);
    };
    int ok = 0, failed = 0, cancelled = 0;
    std::string last;
    for (size_t pi = 0; pi < packs.size(); ++pi) {
        const PackStatus& p = packs[pi];
        if (sh->cancel.load() == 2) {  // CANCEL ALL: the packs after it are not begun
            ++cancelled;
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(sh->m);
            sh->pack = int(pi) + 1;
        }
        std::vector<std::string> paths, downloaded;
        modsync::InstallOptions opt;
        opt.wholePack = true;
        opt.source = "pack";
        opt.inPlace = true;
        std::string err;
        // The plan: which zips to download, and whether the disk has room for them.
        std::vector<const modsync::RemoteZip*> fetch;
        std::set<std::string> kept;
        for (const modsync::RemoteZip& z : p.zips) {
            const std::string k = modsync::keptZipPath(mods, z.name);
            std::string have;
            if (z.size && !z.sha256.empty() && fileSizeOf(k) == z.size && sha256File(k, have) && have == z.sha256) kept.insert(z.name);
            else fetch.push_back(&z);
        }
        // A zip a cancelled try downloaded whole (in dl/) needs no more room.
        auto whole = [&](const modsync::RemoteZip& z) { return z.size && fileSizeOf(dl + z.name) == z.size; };
        uint64_t need = 0;
        std::vector<const modsync::RemoteZip*> toGet;
        for (const modsync::RemoteZip* z : fetch)
            if (!whole(*z)) {
                need += z->size;
                toGet.push_back(z);
            }
        std::error_code es;
        fs::create_directories(toPath(dl), es);
        const fs::space_info sp = fs::space(toPath(mods), es);
        const uint64_t margin = 64ull << 20;
        const uint64_t room = es || !sp.capacity ? ~uint64_t(0) : sp.available > margin ? uint64_t(sp.available) - margin : 0;
        std::set<std::string> leftOut;
        uint64_t leftBytes = 0;
        if (need > room) {
            std::vector<const modsync::RemoteZip*> bySize = toGet;
            std::stable_sort(bySize.begin(), bySize.end(),
                             [](const modsync::RemoteZip* a, const modsync::RemoteZip* b) { return a->size > b->size; });
            for (const modsync::RemoteZip* z : bySize) {
                if (need <= room) break;
                leftOut.insert(z->name);
                leftBytes += z->size;
                need -= z->size;
            }
        }
        lessToFetch(leftBytes);
        uint64_t fetched = 0;  // of `need`
        bool good = !p.zips.empty();
        for (const modsync::RemoteZip& z : p.zips) {
            if (leftOut.count(z.name)) continue;
            if (kept.count(z.name)) {
                paths.push_back(modsync::keptZipPath(mods, z.name));
            } else {
                sh->setStatus("Downloading " + z.name + "...");
                const bool had = whole(z);
                if (!fetchZip(*sh, http, z, dl + z.name, err)) {
                    good = false;
                    break;
                }
                if (!had) {
                    fetched += z.size;
                    std::lock_guard<std::mutex> lk(sh->m);
                    sh->jobDone += z.size;
                }
                paths.push_back(dl + z.name);
                downloaded.push_back(dl + z.name);
            }
            opt.zipInfo.push_back({z.name, z.sha256, z.size, ""});
        }
        std::error_code ec;
        if (!good) lessToFetch(need - std::min(need, fetched));  // what it would still have downloaded
        if (!good && sh->cancel.load()) {  // CANCEL: this pack left out; its whole zips kept for the next try
            ++cancelled;
            last = prettyName(p.folder) + ": " + std::string(i18n::tr("cancelled"));
            int one = 1;
            sh->cancel.compare_exchange_strong(one, 0);  // CANCEL THIS PACK: the next one goes on
            continue;
        }
        if (good && paths.empty()) {
            good = false;
            err = "no room on the disk for any of its zips (" + sizeText(double(leftBytes)) + ", " +
                  sizeText(double(room)) + " free)";
        }
        opt.leftOut.assign(leftOut.begin(), leftOut.end());
        modsync::InstallResult res;
        if (good) {
            sh->setStatus("Installing " + prettyName(p.folder) + "...");
            sh->changed = true;
            good = modsync::installZips(mods, paths, opt, res);
            err = res.message;
        }
        int one = 1;
        sh->cancel.compare_exchange_strong(one, 0);  // too late for this one: it is in
        if (good) {
            ++ok;
            last = update ? res.message : prettyName(p.folder) + " installed";
            if (!leftOut.empty()) {
                std::string names;
                for (const std::string& n : leftOut) names += (names.empty() ? "" : ", ") + n;
                last += "; left out, no room for them: " + names + " (" + sizeText(double(leftBytes)) + ")";
            }
        } else {
            for (const std::string& path : downloaded) fs::remove(toPath(path), ec);
            ++failed;
            last = prettyName(p.folder) + ": " + (err.empty() ? "failed" : err);
        }
    }
    sh->setStatus(packs.size() == 1 ? last
                                    : std::to_string(ok) + " pack(s) installed" + (failed ? ", " + std::to_string(failed) + " failed" : "") +
                                          (cancelled ? ", " + std::to_string(cancelled) + " cancelled" : "") + ".");
}

void runPackCheck(const std::string& base, PackCheck& pc) {
    net::Http http(base);
    std::string manifestText, apiJson, err;
    modsync::Manifest man;
    bool ok = http.available();
    if (!ok) err = "curl was not found";
    if (ok) ok = http.getText(std::string(modsync::kPacksUrl) + "mod-packs.txt", base + "cache/mod-packs.txt", manifestText, err);
    if (ok && !modsync::parseManifest(manifestText, man)) {
        ok = false;
        err = "the list of packs is empty";
    }
    std::vector<PackStatus> packs;
    if (ok) {
        // Without the API's answer there are no SHA-256 to compare: each pack's files are then read.
        std::string apiErr;
        http.getText(std::string(update::kApi) + "releases/tags/mods", base + "cache/mods-release.json", apiJson, apiErr);
        modsync::FetchRange fetch;
        if (http.canRange())
            fetch = [&http, base](const std::string& url, const std::string& range, std::string& bytes, std::string& e) {
                return http.getText(url, base + "cache/pack-range.bin", bytes, e, range);
            };
        packs = modsync::comparePacks(base + "mods/", apiJson, man, fetch);
    }
    std::lock_guard<std::mutex> lk(pc.m);
    pc.packs = std::move(packs);
    pc.ok = ok;
    pc.message = ok ? "" : "Could not reach the mods release (" + err + ").";
    pc.running = false;
    pc.done = true;
    ++pc.generation;
}

std::string dateOf(long long t) {
    if (t <= 0) return "";
    const std::time_t tt = std::time_t(t);
    char buf[32];
    if (const std::tm* tm = std::localtime(&tt)) {
        std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", tm);
        return buf;
    }
    return "";
}

void undoPack(Shared& sh, const std::string& base, const std::string& folder) {
    std::string msg;
    sh.changed = true;
    modsync::undoChanges(base + "mods/", folder, msg);
    sh.setStatus(msg);
}
void removePack(Shared& sh, const std::string& base, const std::string& folder) {
    std::string msg;
    sh.changed = true;
    modsync::removeMod(base + "mods/", folder, msg);
    sh.setStatus(msg);
}

}  // namespace

int PackCheck::changed() const {
    int n = 0;
    for (const PackStatus& p : packs) n += p.kind == PackStatus::Changed || p.kind == PackStatus::Gone;
    return n;
}

void App::startPackCheck() {
    {
        std::lock_guard<std::mutex> lk(packCheck->m);
        if (packCheck->running) return;
        packCheck->running = true;
    }
    std::thread([pc = packCheck, b = base] { runPackCheck(b, *pc); }).detach();
}

class ModPacksState : public State {
public:
    bool wheelMoves() const override { return true; }  // the wheel moves the selection (issue #104)
    void enter() override {
        App& a = app();
        if (!http_.available()) {
            sh_->status = "curl was not found. Download the packs from the game's Releases page (tag 'mods') and put the zips in mods/.";
            return;
        }
        sh_->status = "Looking at the mods release...";
        a.startPackCheck();  // a fresh look each time the screen opens (one already running is used)
    }

    void update(double) override {
        App& a = app();
        Input& in = a.input;
        bool busy, done;
        {
            std::lock_guard<std::mutex> lk(sh_->m);
            busy = sh_->busy;
            done = sh_->done;
            sh_->done = false;
        }
        if (done) {
            // The library finds the songs that came or went, behind the
            // loading screen - only when the job changed mods/ (a cancelled
            // or failed download did not: issue #208).
            if (sh_->changed.exchange(false)) a.rescanLibrary("MOD PACKS");
            a.startPackCheck();  // what is installed now
        }
        pullCheck();
        sampleSpeed(a.now);
        const int n = int(rows_.size()) + 1;  // + "all"
        if (busy) {
            updateBusy();
            return;
        }
        if (detail_) {
            updateDetail();
            return;
        }
        if (in.up()) { sel_ = (sel_ + n - 1) % n; sfxPlay(Sfx::Scroll); }
        if (in.down()) { sel_ = (sel_ + 1) % n; sfxPlay(Sfx::Scroll); }
        if (in.accept() && n > 1 && http_.available()) {
            if (sel_ == 0) {
                std::vector<PackStatus> todo;
                for (const PackStatus& p : rows_)
                    if (p.kind == PackStatus::NotInstalled) todo.push_back(p);
                if (!todo.empty()) {
                    sfxPlay(Sfx::Confirm);
                    startJob([sh = sh_, http = http_, todo, base = a.base] { installPacks(sh, http, base, todo, false); });
                }
            } else {
                const PackStatus& p = rows_[size_t(sel_ - 1)];
                sfxPlay(Sfx::Confirm);
                if (p.kind == PackStatus::NotInstalled)
                    startJob([sh = sh_, http = http_, p, base = a.base] { installPacks(sh, http, base, {p}, false); });
                else openDetail(p);
            }
        }
        if (in.back()) {
            sfxPlay(Sfx::Cancel);
            a.change(makeFreeplay());
        }
    }

    void draw() override {
        App& a = app();
        gfx::beginCanvas();
        if (pf::on()) {
            drawForge();
            gfx::endCanvas();
            return;
        }
        drawMenuBackground(a.now, 0x5A3C8C, menuPulse());
        gfx::text(FontId::Title, "MOD PACKS", gfx::W / 2, 40, 54, gfx::rgb(0xFFE08A), Align::Center, 3);
        gfx::text(FontId::Ui, "Not all of these mods are by deatuamae67-crypto: the others belong to their creators", gfx::W / 2, 98,
                  17, gfx::fade(WHITE, 0.5f), Align::Center);
        std::string status;
        bool busy;
        {
            std::lock_guard<std::mutex> lk(sh_->m);
            status = sh_->status;
            busy = sh_->busy;
        }
        const Progress pr = progress();
        if (detail_) {
            drawDetail();
        } else {
            float y = 130;
            auto row = [&](int i, const std::string& label, const std::string& right, Color rc) {
                const bool on = i == sel_;
                if (on) DrawRectangleRounded({120, y - 6, 1040, 36}, 0.3f, 6, Color{255, 255, 255, 30});
                gfx::text(FontId::Ui, label, 140, y, 26, on ? gfx::rgb(0xFFFFFF) : gfx::fade(WHITE, 0.7f));
                gfx::text(FontId::Ui, right, 1140, y + 3, 20, rc, Align::Right);
                y += 38;
            };
            if (!rows_.empty()) {
                int missing = 0, changed = 0;
                for (const PackStatus& p : rows_) {
                    missing += p.kind == PackStatus::NotInstalled;
                    changed += p.kind == PackStatus::Changed || p.kind == PackStatus::Gone;
                }
                row(0, "Download every missing pack",
                    std::string(TextFormat(i18n::trf("%d missing"), missing)) + (changed ? ", " + std::string(TextFormat(i18n::trf("%d changed"), changed)) : ""),
                    gfx::fade(WHITE, 0.6f));
                const int first = std::max(1, std::min(sel_ - 6, int(rows_.size()) - 11));
                const float bottom = pr.downloading ? 420.0f : 600.0f;  // a download: its lines and CANCEL below
                for (int i = first; i < int(rows_.size()) + 1 && y < bottom; ++i) {
                    const PackStatus& p = rows_[size_t(i - 1)];
                    Color rc = gfx::fade(WHITE, 0.6f);
                    std::string right = rightText(p, rc);
                    if (right.size() > 58) right = right.substr(0, 55) + "...";
                    row(i, prettyName(p.folder), right, rc);
                }
            } else if (checking_) {
                gfx::text(FontId::Ui, "Looking at the mods release...", gfx::W / 2, 300, 24, gfx::fade(WHITE, 0.7f), Align::Center);
            }
        }
        if (pr.downloading) {  // how far, how fast, how long still - and CANCEL
            float ly = 440;
            for (const std::string& l : progressLines(pr)) {
                i18n::Untranslated already;
                gfx::text(FontId::Ui, l, gfx::W / 2, ly, 20, gfx::fade(WHITE, 0.85f), Align::Center);
                ly += 28;
            }
            const std::vector<std::string> labels = cancelLabels(pr);
            float total = 0;
            for (const std::string& l : labels) total += gfx::measure(FontId::Ui, l, 26).x + 60;
            float x = gfx::W / 2 - total / 2;
            for (size_t i = 0; i < labels.size(); ++i) {
                const float w = gfx::measure(FontId::Ui, labels[i], 26).x + 40;
                const bool on = int(i) == cancelSel_;
                DrawRectangleRounded({x, 536, w, 44}, 0.4f, 6, on ? Color{255, 210, 90, 220} : Color{255, 255, 255, 40});
                i18n::Untranslated already;
                gfx::text(FontId::Ui, labels[i], x + w / 2, 545, 26, on ? Color{20, 10, 30, 255} : gfx::fade(WHITE, 0.8f), Align::Center);
                x += w + 20;
            }
        }
        gfx::text(FontId::Ui, confirmCancel_ ? confirmText() : status, gfx::W / 2, 620, 20, gfx::fade(WHITE, 0.8f), Align::Center);
        gfx::text(FontId::Ui, helpText(busy, pr), gfx::W / 2, 670, 20, gfx::fade(WHITE, 0.55f), Align::Center);
        gfx::endCanvas();
    }

    // PulseForge's CONTENT VAULT: the packs in its list panel, what each is
    // at the right, the release's word in the status band.
    void drawForge() {
        App& a = app();
        const double now = a.now;
        const pf::Palette pal = pf::palette();
        pf::background(now);
        pf::surface(pf::Surface::Mods, now);
        pf::title("MOD PACKS");
        std::string status;
        bool busy;
        {
            std::lock_guard<std::mutex> lk(sh_->m);
            status = sh_->status;
            busy = sh_->busy;
        }
        const Progress pr = progress();
        if (!a.touchMode) pf::hint(helpText(busy, pr));
        pf::volume();
        const Rectangle area{150, 118, 980, 546};
        pf::panel(area);
        pf::text("Not all of these mods are by deatuamae67-crypto: the others belong to their creators", 170, 130, 1.0f, pal.muted);
        if (detail_) {
            drawForgeDetail(area);
        } else if (!rows_.empty()) {
            int missing = 0, changed = 0;
            for (const PackStatus& p : rows_) {
                missing += p.kind == PackStatus::NotInstalled;
                changed += p.kind == PackStatus::Changed || p.kind == PackStatus::Gone;
            }
            const std::string all = std::string(TextFormat(i18n::trf("%d missing"), missing)) +
                                    (changed ? ", " + std::string(TextFormat(i18n::trf("%d changed"), changed)) : "");
            // A download going on: its lines and CANCEL at the bottom of the panel.
            const float listH = pr.downloading ? area.height - 40 - 190 : area.height - 40;
            pf::rows(int(rows_.size()) + 1, [&](int i) {
                if (i == 0) return pf::Row{std::string(i18n::tr("Download every missing pack")), all, false, {}};
                const PackStatus& p = rows_[size_t(i - 1)];
                Color rc{0, 0, 0, 0};
                std::string right = i18n::trText(rightText(p, rc));
                return pf::Row{prettyName(p.folder), pf::fit(right, 1.15f, 420), false, rc};
            }, sel_, {area.x, area.y + 34, area.width, listH}, 30, 1.15f, now);
        } else if (checking_) {
            pf::text("Looking at the mods release...", gfx::W / 2, 360, 1.45f, pal.muted, Align::Center);
        }
        if (pr.downloading && !detail_) drawForgeProgress(area, pr);
        const std::string shown = confirmCancel_ ? confirmText() : std::string(i18n::trText(status));
        pf::statusBar(pf::fit(shown, 1.45f, gfx::W - 84), confirmCancel_ ? pf::kBad : busy ? pal.accent : pf::kGood);
    }

    // The download going on, at the bottom of the panel: its lines, then the
    // CANCEL buttons as the detail's actions are drawn.
    void drawForgeProgress(Rectangle area, const Progress& pr) {
        const pf::Palette pal = pf::palette();
        const std::vector<std::string> lines = progressLines(pr);
        float y = area.y + area.height - 74 - 18 - 26.0f * float(lines.size());
        DrawRectangleRec({area.x + 20, y - 14, area.width - 40, 1}, Color{pal.accent.r, pal.accent.g, pal.accent.b, 90});
        for (size_t i = 0; i < lines.size(); ++i) {
            i18n::Untranslated already;
            pf::text(pf::fit(lines[i], 1.15f, area.width - 80), area.x + area.width / 2, y, 1.15f, i == 0 ? pal.text : pal.muted,
                     Align::Center);
            y += 26;
        }
        // A bar for the file: how much of it came.
        if (pr.total) {
            const Rectangle bar{area.x + 40, y - 4, area.width - 80, 6};
            DrawRectangleRec(bar, pal.header);
            DrawRectangleRec({bar.x, bar.y, bar.width * float(std::min<double>(1.0, double(pr.done) / double(pr.total))), bar.height},
                             pal.accent);
        }
        const std::vector<std::string> labels = cancelLabels(pr);
        const float scale = 1.45f;
        float total = 0;
        for (const std::string& l : labels) total += pf::width(l, scale) + 40 + 20;
        float x = area.x + area.width / 2 - (total - 20) / 2;
        const float by = area.y + area.height - 74;
        i18n::Untranslated already;
        for (size_t i = 0; i < labels.size(); ++i) {
            const float w = pf::width(labels[i], scale) + 40;
            const bool on = int(i) == cancelSel_;
            DrawRectangleRec({x, by, w, 40}, on ? pal.selected : pal.header);
            DrawRectangleLinesEx({x, by, w, 40}, 1, on ? pal.accent : Color{pal.accent.r, pal.accent.g, pal.accent.b, 90});
            if (on) DrawRectangleRec({x, by, 4, 40}, pal.accent);
            pf::text(labels[i], x + w / 2, by + 14, scale, on ? pal.title : pal.text, Align::Center);
            x += w + 20;
        }
    }

    void drawForgeDetail(Rectangle area) {
        const pf::Palette pal = pf::palette();
        const PackStatus& p = detailPack_;
        {
            i18n::Untranslated asIs;
            pf::text(pf::fit(pf::upper(prettyName(p.folder)), 2.0f, area.width - 80), area.x + 40, area.y + 60, 2.0f, pal.title);
        }
        float y = area.y + 104;
        auto line = [&](const std::string& s, Color c, float scale = 1.15f) {
            if (y > area.y + 400) return;
            const std::string shown(i18n::trText(s));
            i18n::Untranslated already;
            pf::text(pf::fit(shown, scale, area.width - 80), area.x + 40, y, scale, c);
            y += 8.0f * scale + 8;
        };
        switch (p.kind) {
            case PackStatus::Changed:
                line("Changed on the release since it was installed: " + (p.diffKnown ? p.diff.summary() : std::string("a new version")),
                     Color{255, 210, 90, 255}, 1.3f);
                break;
            case PackStatus::Gone: line("No longer on the mods release.", pf::kBad, 1.3f); break;
            case PackStatus::UpToDate: line("Installed, the same as on the release.", pal.text, 1.3f); break;
            case PackStatus::Unknown:
                line("Installed; not compared with the release" + (p.note.empty() ? std::string(".") : " (" + p.note + ")."), pal.text, 1.3f);
                break;
            default: break;
        }
        if (p.legacy) line("Installed before the game kept a record of the packs' files: installing it again starts one.", pal.muted);
        auto names = [](const std::vector<std::string>& v) {
            std::string s;
            for (size_t i = 0; i < v.size() && i < 8; ++i) s += (i ? ", " : "") + prettyName(v[i]);
            if (v.size() > 8) s += " and " + std::to_string(v.size() - 8) + " more";
            return s;
        };
        if (p.diffKnown) {
            if (!p.diff.songsAdded.empty()) line("Songs added: " + names(p.diff.songsAdded), pf::kGood);
            if (!p.diff.songsRemoved.empty()) line("Songs removed: " + names(p.diff.songsRemoved), pf::kBad);
            int shown = 0;
            const int room = 9;
            for (const std::string& f : p.diff.added)
                if (shown++ < room) line("+ " + f, pf::kGood, 1.0f);
            for (const std::string& f : p.diff.changed)
                if (shown++ < room) line("~ " + f, Color{255, 224, 138, 255}, 1.0f);
            for (const std::string& f : p.diff.removed)
                if (shown++ < room) line("- " + f, pf::kBad, 1.0f);
            if (shown > room) line("... and " + std::to_string(shown - room) + " more files", pal.muted, 1.0f);
        }
        if (undo_.exists) {
            const std::string last = std::string(i18n::tr("Last change installed")) + " (" + dateOf(undo_.when) + "): " + undo_.summary;
            i18n::Untranslated already;
            pf::text(pf::fit(last, 1.0f, area.width - 80), area.x + 40, area.y + 432, 1.0f, pal.muted);
        }
        // The actions as PulseForge's buttons: the chosen one lit.
        const float scale = 1.45f;
        float total = 0;
        std::vector<std::string> labels;
        for (size_t i = 0; i < actions_.size(); ++i) {
            std::string l = i18n::trText(label(actions_[i]));
            if (actions_[i] == Act::Remove && confirm_ && int(i) == act_) l = i18n::trText("SURE? ENTER");
            labels.push_back(l);
            total += pf::width(l, scale) + 40 + 20;
        }
        float x = area.x + area.width / 2 - (total - 20) / 2;
        const float by = area.y + area.height - 74;
        i18n::Untranslated already;
        for (size_t i = 0; i < labels.size(); ++i) {
            const float w = pf::width(labels[i], scale) + 40;
            const bool on = int(i) == act_;
            DrawRectangleRec({x, by, w, 40}, on ? pal.selected : pal.header);
            DrawRectangleLinesEx({x, by, w, 40}, 1, on ? pal.accent : Color{pal.accent.r, pal.accent.g, pal.accent.b, 90});
            if (on) DrawRectangleRec({x, by, 4, 40}, pal.accent);
            pf::text(labels[i], x + w / 2, by + 14, scale, on ? pal.title : pal.text, Align::Center);
            x += w + 20;
        }
    }

    ~ModPacksState() override {
        if (!worker_.joinable()) return;
        // Closed with a job going (the game closing): its download stops at
        // once - what came stays, to go on from there next time - and so do
        // the packs after it. A job that has not ended within 2 s is left to
        // end by itself: it holds only what it shares (sh_, a copy of http_).
        sh_->keepParts = true;
        sh_->cancel = 2;
        sh_->stopDownload();
        bool busy = true;
        for (int i = 0; i < 200 && busy; ++i) {
            {
                std::lock_guard<std::mutex> lk(sh_->m);
                busy = sh_->busy;
            }
            if (busy) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (busy) worker_.detach();
        else worker_.join();
    }

private:
    enum class Act { Install, Undo, Remove, Back };

    Progress progress() const {
        Progress p;
        std::lock_guard<std::mutex> lk(sh_->m);
        if (!sh_->busy || !sh_->transfer) return p;
        p.downloading = true;
        p.file = sh_->file;
        p.done = sh_->transfer->done.load();
        p.total = sh_->transfer->total.load();
        p.streams = sh_->transfer->streams.load();
        p.waiting = sh_->transfer->waiting.load();
        p.jobDone = sh_->jobDone;
        p.jobBytes = sh_->jobBytes;
        p.pack = sh_->pack;
        p.packs = sh_->packs;
        return p;
    }
    // Its bytes over the last 4 s, for the speed (one sample a frame; a new
    // file, or one that started again, starts them again).
    void sampleSpeed(double now) {
        const Progress p = progress();
        if (!p.downloading) {
            samples_.clear();
            return;
        }
        if (p.file != sampledFile_ || (!samples_.empty() && p.done < samples_.back().bytes)) {
            samples_.clear();
            sampledFile_ = p.file;
        }
        samples_.push_back({now, p.done});
        while (samples_.size() > 2 && now - samples_.front().at > 4.0) samples_.pop_front();
    }
    double speed() const {  // bytes a second; 0 while not known yet
        if (samples_.size() < 2) return 0;
        const double dt = samples_.back().at - samples_.front().at;
        if (dt < 0.75) return 0;
        return double(samples_.back().bytes - samples_.front().bytes) / dt;
    }
    // "GodsHand-mod-x.zip: 45 MB of 313 MB (14%)", "12 MB/s, 21 s left" and,
    // for several packs, "Pack 2 of 7. All of them: 1.2 GB of 4.5 GB, 6 min 10 s left".
    std::vector<std::string> progressLines(const Progress& p) const {
        std::vector<std::string> v;
        if (p.total)
            v.push_back(TextFormat(i18n::trf("%s: %s of %s (%d%%)"), p.file.c_str(), sizeText(double(p.done)).c_str(),
                                   sizeText(double(p.total)).c_str(), int(100.0 * double(std::min(p.done, p.total)) / double(p.total))));
        else
            v.push_back(TextFormat(i18n::trf("%s: %s"), p.file.c_str(), sizeText(double(p.done)).c_str()));
        const double sp = speed();
        if (p.waiting > 0)  // the Wi-Fi or mobile data gone: tried again until it is back
            v.push_back(TextFormat(i18n::trf("Connection lost: trying again (%s)..."), timeLeft(double(p.waiting)).c_str()));
        else if (sp <= 0) v.push_back(std::string(i18n::tr("Measuring the speed...")));
        else if (p.streams > 1 && p.total > p.done)
            v.push_back(TextFormat(i18n::trf("%s/s over %d connections, %s left"), sizeText(sp).c_str(), p.streams,
                                   timeLeft(double(p.total - p.done) / sp).c_str()));
        else if (p.total > p.done)
            v.push_back(TextFormat(i18n::trf("%s/s, %s left"), sizeText(sp).c_str(), timeLeft(double(p.total - p.done) / sp).c_str()));
        else
            v.push_back(TextFormat(i18n::trf("%s/s"), sizeText(sp).c_str()));
        if (p.packs > 1) {
            const uint64_t all = p.jobDone + p.done;
            if (sp > 0 && p.jobBytes > all)
                v.push_back(TextFormat(i18n::trf("Pack %d of %d. All of them: %s of %s, %s left"), p.pack, p.packs,
                                       sizeText(double(all)).c_str(), sizeText(double(p.jobBytes)).c_str(),
                                       timeLeft(double(p.jobBytes - all) / sp).c_str()));
            else
                v.push_back(TextFormat(i18n::trf("Pack %d of %d. All of them: %s of %s"), p.pack, p.packs, sizeText(double(all)).c_str(),
                                       sizeText(double(std::max(p.jobBytes, all))).c_str()));
        }
        return v;
    }
    // CANCEL THIS PACK and CANCEL ALL for several packs, CANCEL for one (translated).
    std::vector<std::string> cancelLabels(const Progress& p) const {
        if (p.packs > 1) return {i18n::trText("CANCEL THIS PACK"), i18n::trText("CANCEL ALL")};
        return {i18n::trText("CANCEL")};
    }
    std::string confirmText() const {
        return i18n::trText(app().touchMode ? "BACK again cancels every download." : "ESC again cancels every download.");
    }
    std::string helpText(bool busy, const Progress& p) const {
        const bool touch = app().touchMode;
        if (busy && p.downloading)
            return i18n::trText(p.packs > 1 ? (touch ? "LEFT/RIGHT choose   OK do it   BACK cancel all"
                                                     : "LEFT/RIGHT choose   ENTER do it   ESC cancel all")
                                            : (touch ? "OK or BACK cancels the download" : "ENTER or ESC cancels the download"));
        if (busy) return i18n::trText("Working... please wait");
        if (detail_) return i18n::trText(touch ? "LEFT/RIGHT choose   OK do it   BACK" : "LEFT/RIGHT choose   ENTER do it   ESC back");
        return i18n::trText(touch ? "OK download / details" : "UP/DOWN select   ENTER download or see the changes   ESC back");
    }
    // A job going: while it downloads, the CANCEL buttons (LEFT/RIGHT, ENTER)
    // and ESC, twice (the first only asks), for all of it.
    void updateBusy() {
        App& a = app();
        Input& in = a.input;
        const Progress p = progress();
        if (!p.downloading) {
            confirmCancel_ = false;
            return;
        }
        const int n = p.packs > 1 ? 2 : 1;
        cancelSel_ = std::min(cancelSel_, n - 1);
        if (confirmCancel_ && a.now - confirmAt_ > 4.0) confirmCancel_ = false;
        if (n > 1 && in.left()) { cancelSel_ = (cancelSel_ + n - 1) % n; confirmCancel_ = false; sfxPlay(Sfx::Scroll); }
        if (n > 1 && in.right()) { cancelSel_ = (cancelSel_ + 1) % n; confirmCancel_ = false; sfxPlay(Sfx::Scroll); }
        if (in.back()) {
            if (!confirmCancel_) {
                confirmCancel_ = true;
                confirmAt_ = a.now;
                sfxPlay(Sfx::Scroll);
            } else {
                cancelJob(2);
            }
            return;
        }
        if (in.accept()) cancelJob(n > 1 && cancelSel_ == 0 ? 1 : 2);
    }
    void cancelJob(int what) {  // 1: the pack it is at, 2: all
        confirmCancel_ = false;
        sh_->keepParts = false;
        sh_->cancel = what;
        sh_->stopDownload();
        sh_->setStatus(what == 2 ? "Cancelling the downloads..." : "Cancelling this pack...");
        sfxPlay(Sfx::Cancel);
    }

    // The rows follow the last check (the packs of the release, then those gone from it).
    void pullCheck() {
        App& a = app();
        std::lock_guard<std::mutex> lk(a.packCheck->m);
        checking_ = a.packCheck->running;
        if (a.packCheck->generation == seenGeneration_) return;
        seenGeneration_ = a.packCheck->generation;
        rows_ = a.packCheck->packs;
        sel_ = std::min(sel_, int(rows_.size()));
        std::lock_guard<std::mutex> lk2(sh_->m);
        if (!a.packCheck->ok) {
            sh_->status = a.packCheck->message;
        } else if (sh_->status.rfind("Looking", 0) == 0 || sh_->status.empty()) {
            const int changed = a.packCheck->changed();
            sh_->status = changed ? TextFormat(i18n::trf("%d packs: %d changed on the release since you installed them."), int(rows_.size()), changed)
                                  : TextFormat(i18n::trf("%d packs."), int(rows_.size()));
        }
        if (detail_) {
            for (const PackStatus& p : rows_)
                if (p.folder == detailPack_.folder) detailPack_ = p;
            actions_ = actionsFor(detailPack_);
            act_ = std::min(act_, int(actions_.size()) - 1);
        }
    }

    std::vector<Act> actionsFor(const PackStatus& p) const {
        std::vector<Act> v;
        if (p.kind == PackStatus::Changed || p.kind == PackStatus::Unknown || p.legacy) v.push_back(Act::Install);
        if (undo_.exists) v.push_back(Act::Undo);
        modsync::Record r;
        if (modsync::loadRecord(app().base + "mods/", p.folder, r)) v.push_back(Act::Remove);
        v.push_back(Act::Back);
        return v;
    }
    // A pack's state, as its row shows it at the right (and the colour for it).
    static std::string rightText(const PackStatus& p, Color& rc) {
        switch (p.kind) {
            case PackStatus::NotInstalled: return p.zips.size() > 1 ? std::to_string(p.zips.size()) + " parts" : "";
            case PackStatus::UpToDate: return "installed";
            case PackStatus::Changed:
                rc = gfx::rgb(0xFFD25A);
                return "CHANGED: " + (p.diffKnown ? p.diff.summary() : std::string("new version"));
            case PackStatus::Gone:
                rc = gfx::rgb(0xFF7A7A);
                return "TAKEN OFF THE RELEASE";
            case PackStatus::Unknown: return "installed (not compared)";
        }
        return {};
    }
    static const char* label(Act a) {
        switch (a) {
            case Act::Install: return "INSTALL CHANGES";
            case Act::Undo: return "REMOVE CHANGES";
            case Act::Remove: return "REMOVE PACK";
            default: return "BACK";
        }
    }

    void openDetail(const PackStatus& p) {
        detail_ = true;
        detailPack_ = p;
        undo_ = modsync::undoInfo(app().base + "mods/", p.folder);
        actions_ = actionsFor(p);
        act_ = 0;
        confirm_ = false;
    }

    void updateDetail() {
        App& a = app();
        Input& in = a.input;
        const int n = int(actions_.size());
        if (in.left()) { act_ = (act_ + n - 1) % n; confirm_ = false; sfxPlay(Sfx::Scroll); }
        if (in.right()) { act_ = (act_ + 1) % n; confirm_ = false; sfxPlay(Sfx::Scroll); }
        if (in.back()) {
            sfxPlay(Sfx::Cancel);
            detail_ = false;
            return;
        }
        if (!in.accept()) return;
        const Act act = actions_[size_t(act_)];
        if (act == Act::Back) {
            sfxPlay(Sfx::Cancel);
            detail_ = false;
            return;
        }
        if (act == Act::Remove && !confirm_) {  // ENTER twice: it deletes files
            confirm_ = true;
            sfxPlay(Sfx::Scroll);
            return;
        }
        sfxPlay(Sfx::Confirm);
        const PackStatus p = detailPack_;
        const std::string base = a.base;
        detail_ = false;
        if (act == Act::Install) startJob([sh = sh_, http = http_, p, base] { installPacks(sh, http, base, {p}, true); });
        else if (act == Act::Undo) startJob([sh = sh_, p, base] { undoPack(*sh, base, p.folder); });
        else startJob([sh = sh_, p, base] { removePack(*sh, base, p.folder); });
    }

    void drawDetail() {
        const PackStatus& p = detailPack_;
        DrawRectangleRounded({100, 120, 1080, 480}, 0.05f, 8, Color{10, 6, 24, 220});
        gfx::text(FontId::Title, prettyName(p.folder), gfx::W / 2, 132, 34, gfx::rgb(0xFFE08A), Align::Center, 2);
        float y = 182;
        auto line = [&](const std::string& s, Color c, float size = 20) {
            if (y > 520) return;
            gfx::text(FontId::Ui, s.size() > 100 ? s.substr(0, 97) + "..." : s, 130, y, size, c);
            y += size + 6;
        };
        switch (p.kind) {
            case PackStatus::Changed:
                line("Changed on the release since it was installed: " + (p.diffKnown ? p.diff.summary() : std::string("a new version")),
                     gfx::rgb(0xFFD25A), 22);
                break;
            case PackStatus::Gone: line("No longer on the mods release.", gfx::rgb(0xFF7A7A), 22); break;
            case PackStatus::UpToDate: line("Installed, the same as on the release.", gfx::fade(WHITE, 0.85f), 22); break;
            case PackStatus::Unknown:
                line("Installed; not compared with the release" + (p.note.empty() ? std::string(".") : " (" + p.note + ")."),
                     gfx::fade(WHITE, 0.85f), 22);
                break;
            default: break;
        }
        if (p.legacy) line("Installed before the game kept a record of the packs' files: installing it again starts one.", gfx::fade(WHITE, 0.6f));
        auto names = [](const std::vector<std::string>& v) {
            std::string s;
            for (size_t i = 0; i < v.size() && i < 8; ++i) s += (i ? ", " : "") + prettyName(v[i]);
            if (v.size() > 8) s += " and " + std::to_string(v.size() - 8) + " more";
            return s;
        };
        if (p.diffKnown) {
            if (!p.diff.songsAdded.empty()) line("Songs added: " + names(p.diff.songsAdded), gfx::rgb(0x9CFF9C));
            if (!p.diff.songsRemoved.empty()) line("Songs removed: " + names(p.diff.songsRemoved), gfx::rgb(0xFF9C9C));
            int shown = 0;
            const int room = 9;
            for (const std::string& f : p.diff.added)
                if (shown++ < room) line("+ " + f, gfx::rgb(0x9CFF9C), 18);
            for (const std::string& f : p.diff.changed)
                if (shown++ < room) line("~ " + f, gfx::rgb(0xFFE08A), 18);
            for (const std::string& f : p.diff.removed)
                if (shown++ < room) line("- " + f, gfx::rgb(0xFF9C9C), 18);
            if (shown > room) line("... and " + std::to_string(shown - room) + " more files", gfx::fade(WHITE, 0.6f), 18);
        }
        y = std::max(y, 470.0f);
        if (undo_.exists)
            gfx::text(FontId::Ui, "Last change installed (" + dateOf(undo_.when) + "): " + undo_.summary + "  -  REMOVE CHANGES puts it back",
                      gfx::W / 2, 500, 17, gfx::fade(WHITE, 0.6f), Align::Center);
        float x = 0, total = 0;
        for (const Act a : actions_) total += gfx::measure(FontId::Ui, label(a), 26).x + 60;
        x = gfx::W / 2 - total / 2;
        for (size_t i = 0; i < actions_.size(); ++i) {
            std::string l = label(actions_[i]);
            if (actions_[i] == Act::Remove && confirm_ && int(i) == act_) l = "SURE? ENTER";
            const float w = gfx::measure(FontId::Ui, l, 26).x + 40;
            const bool on = int(i) == act_;
            DrawRectangleRounded({x, 536, w, 44}, 0.4f, 6, on ? Color{255, 210, 90, 220} : Color{255, 255, 255, 40});
            gfx::text(FontId::Ui, l, x + w / 2, 545, 26, on ? Color{20, 10, 30, 255} : gfx::fade(WHITE, 0.8f), Align::Center);
            x += w + 20;
        }
    }

    void startJob(std::function<void()> fn) {
        if (worker_.joinable()) worker_.join();
        {
            std::lock_guard<std::mutex> lk(sh_->m);
            sh_->busy = true;
            sh_->transfer.reset();
            sh_->packs = 0;
        }
        sh_->cancel = 0;
        sh_->keepParts = false;
        sh_->changed = false;
        sh_->streams = app().settings.downloadStreams;
        confirmCancel_ = false;
        cancelSel_ = 0;
        // The thread holds the job and what it shares, never the screen.
        worker_ = std::thread([sh = sh_, fn = std::move(fn)] {
            fn();
            std::lock_guard<std::mutex> lk(sh->m);
            sh->busy = false;
            sh->transfer.reset();
            sh->done = true;
        });
    }

    std::shared_ptr<Shared> sh_ = std::make_shared<Shared>();
    net::Http http_{app().base};
    std::thread worker_;
    std::vector<PackStatus> rows_;
    int seenGeneration_ = -1;
    bool checking_ = false;
    int sel_ = 0;
    bool detail_ = false, confirm_ = false;
    PackStatus detailPack_;
    modsync::UndoInfo undo_;
    std::vector<Act> actions_;
    int act_ = 0;
    // The download's speed (sampleSpeed) and its CANCEL buttons.
    struct Sample {
        double at;
        uint64_t bytes;
    };
    std::deque<Sample> samples_;
    std::string sampledFile_;
    int cancelSel_ = 0;
    bool confirmCancel_ = false;
    double confirmAt_ = 0;
};

std::unique_ptr<State> makeModPacks() { return std::make_unique<ModPacksState>(); }

}  // namespace gh
