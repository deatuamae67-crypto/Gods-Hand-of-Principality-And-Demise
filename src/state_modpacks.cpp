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
#include <cstdio>
#include <ctime>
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

// Shared with the screen's worker thread.
struct Shared {
    std::mutex m;
    std::string status;
    std::string currentFile;  // .part being written
    bool busy = false, done = false;
};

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
            // The library finds the songs that came or went.
            a.library.scan(a.base, [](const std::string& zip, double f) {
                BeginDrawing();
                ClearBackground(Color{12, 8, 20, 255});
                const char* t1 = TextFormat(i18n::trf("Installing %s"), zip.c_str());
                const int w = GetScreenWidth(), h = GetScreenHeight();
                DrawText(t1, (w - MeasureText(t1, 24)) / 2, h / 2 - 30, 24, RAYWHITE);
                DrawRectangle(w / 4, h / 2 + 10, int(w / 2 * f), 10, Color{200, 160, 255, 255});
                EndDrawing();
                PollInputEvents();
                SwapScreenBuffer();
            });
            a.startPackCheck();  // what is installed now
        }
        pullCheck();
        const int n = int(rows_.size()) + 1;  // + "all"
        if (busy) return;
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
                    startJob([this, todo, base = a.base] { install(base, todo, false); });
                }
            } else {
                const PackStatus& p = rows_[size_t(sel_ - 1)];
                sfxPlay(Sfx::Confirm);
                if (p.kind == PackStatus::NotInstalled) startJob([this, p, base = a.base] { install(base, {p}, false); });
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
        std::string status, current;
        bool busy;
        {
            std::lock_guard<std::mutex> lk(sh_->m);
            status = sh_->status;
            current = sh_->currentFile;
            busy = sh_->busy;
        }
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
                for (int i = first; i < int(rows_.size()) + 1 && y < 600; ++i) {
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
        if (busy && !current.empty()) status += TextFormat("  (%.1f MB)", double(fileSizeOf(current)) / 1e6);
        gfx::text(FontId::Ui, status, gfx::W / 2, 620, 20, gfx::fade(WHITE, 0.8f), Align::Center);
        const char* help = busy      ? "Working... please wait"
                           : detail_ ? (a.touchMode ? "LEFT/RIGHT choose   OK do it   BACK" : "LEFT/RIGHT choose   ENTER do it   ESC back")
                           : a.touchMode ? "OK download / details"
                                         : "UP/DOWN select   ENTER download or see the changes   ESC back";
        gfx::text(FontId::Ui, help, gfx::W / 2, 670, 20, gfx::fade(WHITE, 0.55f), Align::Center);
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
        std::string status, current;
        bool busy;
        {
            std::lock_guard<std::mutex> lk(sh_->m);
            status = sh_->status;
            current = sh_->currentFile;
            busy = sh_->busy;
        }
        if (!a.touchMode)
            pf::hint(busy ? "Working... please wait"
                     : detail_ ? "LEFT/RIGHT choose   ENTER do it   ESC back"
                               : "UP/DOWN select   ENTER download or see the changes   ESC back");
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
            pf::rows(int(rows_.size()) + 1, [&](int i) {
                if (i == 0) return pf::Row{std::string(i18n::tr("Download every missing pack")), all, false, {}};
                const PackStatus& p = rows_[size_t(i - 1)];
                Color rc{0, 0, 0, 0};
                std::string right = i18n::trText(rightText(p, rc));
                return pf::Row{prettyName(p.folder), pf::fit(right, 1.15f, 420), false, rc};
            }, sel_, {area.x, area.y + 34, area.width, area.height - 40}, 30, 1.15f, now);
        } else if (checking_) {
            pf::text("Looking at the mods release...", gfx::W / 2, 360, 1.45f, pal.muted, Align::Center);
        }
        if (busy && !current.empty()) status += TextFormat("  (%.1f MB)", double(fileSizeOf(current)) / 1e6);
        pf::statusBar(pf::fit(std::string(i18n::trText(status)), 1.45f, gfx::W - 84), busy ? pal.accent : pf::kGood);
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
        if (worker_.joinable()) worker_.join();
    }

private:
    enum class Act { Install, Undo, Remove, Back };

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
        if (act == Act::Install) startJob([this, p, base] { install(base, {p}, true); });
        else if (act == Act::Undo) startJob([this, p, base] { undo(base, p.folder); });
        else startJob([this, p, base] { remove(base, p.folder); });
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
        }
        worker_ = std::thread([this, fn] {
            fn();
            std::lock_guard<std::mutex> lk(sh_->m);
            sh_->busy = false;
            sh_->currentFile.clear();
            sh_->done = true;
        });
    }
    void setStatus(const std::string& s) {
        std::lock_guard<std::mutex> lk(sh_->m);
        sh_->status = s;
    }

    // A pack's zip, downloaded and checked against what GitHub says of it.
    bool fetchZip(const modsync::RemoteZip& z, const std::string& dest, std::string& err) {
        {
            std::lock_guard<std::mutex> lk(sh_->m);
            sh_->currentFile = dest + ".part";
        }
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
        if (!http_.get(z.url, dest, err)) return false;
        if (z.size && fileSizeOf(dest) != z.size) {
            err = "incomplete download";
            fs::remove(toPath(dest), ec);
            return false;
        }
        std::string hex;
        if (!z.sha256.empty() && (!sha256File(dest, hex) || hex != z.sha256)) {
            err = "damaged download (its SHA-256 differs from GitHub's)";
            fs::remove(toPath(dest), ec);
            return false;
        }
        return true;
    }

    // Downloads each pack's zips and installs them, read inside them (2.9.1:
    // nothing unpacked; a pack installed before gets its changes, and the
    // last change can be removed again). A zip kept from the last install
    // that is the release's own is not downloaded again. When the disk has
    // no room for all the downloads, only the biggest are left out - the
    // small ones are installed - and the pack stays changed until there is.
    void install(const std::string& base, const std::vector<PackStatus>& packs, bool update) {
        const std::string mods = base + "mods/", dl = mods + ".installed/dl/";
        int ok = 0, failed = 0;
        std::string last;
        for (const PackStatus& p : packs) {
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
            uint64_t need = 0;
            for (const modsync::RemoteZip* z : fetch) need += z->size;
            std::error_code es;
            fs::create_directories(toPath(dl), es);
            const fs::space_info sp = fs::space(toPath(mods), es);
            const uint64_t margin = 64ull << 20;
            const uint64_t room = es || !sp.capacity ? ~uint64_t(0) : sp.available > margin ? uint64_t(sp.available) - margin : 0;
            std::set<std::string> leftOut;
            uint64_t leftBytes = 0;
            if (need > room) {
                std::vector<const modsync::RemoteZip*> bySize = fetch;
                std::stable_sort(bySize.begin(), bySize.end(),
                                 [](const modsync::RemoteZip* a, const modsync::RemoteZip* b) { return a->size > b->size; });
                for (const modsync::RemoteZip* z : bySize) {
                    if (need <= room) break;
                    leftOut.insert(z->name);
                    leftBytes += z->size;
                    need -= z->size;
                }
            }
            bool good = !p.zips.empty();
            for (const modsync::RemoteZip& z : p.zips) {
                if (leftOut.count(z.name)) continue;
                if (kept.count(z.name)) {
                    paths.push_back(modsync::keptZipPath(mods, z.name));
                } else {
                    setStatus("Downloading " + z.name + "...");
                    if (!fetchZip(z, dl + z.name, err)) {
                        good = false;
                        break;
                    }
                    paths.push_back(dl + z.name);
                    downloaded.push_back(dl + z.name);
                }
                opt.zipInfo.push_back({z.name, z.sha256, z.size, ""});
            }
            if (good && paths.empty()) {
                good = false;
                err = "no room on the disk for any of its zips (" + sizeText(double(leftBytes)) + ", " +
                      sizeText(double(room)) + " free)";
            }
            opt.leftOut.assign(leftOut.begin(), leftOut.end());
            modsync::InstallResult res;
            if (good) {
                setStatus("Installing " + prettyName(p.folder) + "...");
                good = modsync::installZips(mods, paths, opt, res);
                err = res.message;
            }
            std::error_code ec;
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
        setStatus(packs.size() == 1 ? last
                                    : std::to_string(ok) + " pack(s) installed" + (failed ? ", " + std::to_string(failed) + " failed." : "."));
    }
    void undo(const std::string& base, const std::string& folder) {
        std::string msg;
        modsync::undoChanges(base + "mods/", folder, msg);
        setStatus(msg);
    }
    void remove(const std::string& base, const std::string& folder) {
        std::string msg;
        modsync::removeMod(base + "mods/", folder, msg);
        setStatus(msg);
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
};

std::unique_ptr<State> makeModPacks() { return std::make_unique<ModPacksState>(); }

}  // namespace gh
