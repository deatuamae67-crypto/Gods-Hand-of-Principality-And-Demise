// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "library.hpp"
#include "mod_sync.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>

#include "autochart.hpp"
#include "chart_stream.hpp"
#include "ghx_split.hpp"
#include "ghx_chart.hpp"
#include "ghx_psych_policy.hpp"
#include "common.hpp"
#include "json.hpp"
#include "json_merge.hpp"
#include "mod_install.hpp"
#include "sha256.hpp"
#include "vfs.hpp"

namespace gh {

namespace fs = std::filesystem;

static fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

static std::string pathStr(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

static std::vector<fs::path> listDir(const fs::path& dir, bool wantDirs) {
    std::vector<fs::path> out;
    for (const vfs::Entry& e : vfs::list(pathStr(dir)))  // a mod's zips too
        if (e.dir == wantDirs) out.push_back(dir / toPath(e.name));
    std::sort(out.begin(), out.end());
    return out;
}

void Library::scan(const std::string& baseDir, const std::function<void(const std::string&, double)>& progress,
                   const std::function<void(const std::string&, double)>& looking) {
    baseDir_ = baseDir;
    songs_.clear();
    assets_ = SongScan();
    for (const SongDef& def : builtinSongs()) {
        SongEntry e;
        e.id = "builtin:" + def.id;
        e.title = def.title;
        e.subtitle = def.blurb;
        e.builtin = true;
        e.def = &def;
        e.diffs = def.diffs;
        e.color = def.color;
        e.opponent = def.opponent;
        songs_.push_back(e);
    }
    const size_t firstCustom = songs_.size();
    const fs::path base = toPath(baseDir);
    installReport_.clear();
    installModZips(pathStr(base / "mods"), installReport_, progress);
    // 2.9.1: mods read inside their zips - the ones installed unpacked
    // before too (their unpacked copy freed) - mounted at their folders.
    modsync::convertToInPlace(pathStr(base / "mods"), installReport_, progress);
    modsync::mountInstalled(pathStr(base / "mods"));
    modsync::dropOldDownloads(pathStr(base / "mods"));

    {
        // Every chart looked at by its ends: none unpacked into the cache
        // while looking (2.9.2, vfs::NoUnpack).
        vfs::NoUnpack noUnpack;
        if (looking) looking("songs", 0.0);
        scanSongsDir(pathStr(base / "songs"), assets_);
        assets_.progress = looking;
        scanModsDir(pathStr(base / "mods"), assets_);
        assets_.progress = nullptr;
    }
    for (SongEntry& e : assets_.songs) songs_.push_back(std::move(e));
    assets_.songs.clear();
    std::sort(songs_.begin() + std::ptrdiff_t(firstCustom), songs_.end(),
              [](const SongEntry& a, const SongEntry& b) { return toLower(a.title) < toLower(b.title); });
    customCount_ = int(songs_.size() - firstCustom);
    report_ = std::to_string(customCount_) + " custom song" + (customCount_ == 1 ? "" : "s") + " found";
}

const SongEntry* Library::find(const std::string& id) const {
    for (const SongEntry& e : songs_)
        if (e.id == id) return &e;
    if (id.rfind("custom:", 0) == 0) {
        const size_t slash = id.rfind('/');
        const std::string key = slash != std::string::npos ? id.substr(slash + 1) : id.substr(7);
        for (const SongEntry& e : songs_)
            if (!e.builtin && e.songKey == key) return &e;
    }
    return nullptr;
}

Library::BuiltinAudio Library::builtinAudio(const SongDef& def) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (cache_.id == def.id && cache_.comp) return cache_;
    BuiltinAudio a;
    a.id = def.id;
    a.comp = compose(def, true);
    auto inst = std::make_shared<Pcm>();
    inst->channels = 2;
    inst->data = std::move(a.comp->inst);
    auto vp = std::make_shared<Pcm>();
    vp->channels = 1;
    vp->data = std::move(a.comp->voiceP);
    auto vo = std::make_shared<Pcm>();
    vo->channels = 1;
    vo->data = std::move(a.comp->voiceO);
    a.inst = inst;
    a.vp = vp;
    a.vo = vo;
    cache_ = a;
    return a;
}

// The whole track decoded (AutoChart reads all of it).
static PcmPtr loadOrNull(const std::string& path) {
    if (path.empty()) return nullptr;
    auto p = std::make_shared<Pcm>();
    std::string err;
    if (!loadAudioFile(path, *p, err)) return nullptr;
    return p;
}

// A song's track: playable at once, decoded while it plays.
static PcmPtr streamOrNull(const std::string& path, double startFraction = 0.0) {
    return loadSongAudio(path, startFraction);
}

#ifdef GH_ENABLE_GHX
// Issue #191: what a .ghx played page by page leaves out - the song's scripts
// (Lua and HScript: the shaders most mods set, their own events), and events
// past the list ghxEventAllowed keeps (the engines' shader and flash events,
// "Glitch Shader add" and the like) - the chart read whole plays, as its JSON
// would. Why the song needs it read whole ("" when it does not): each script
// the scene would load (PlayState::loadScripts), in the song's own mod or in
// mods/ itself, and each event the paged reader refuses.
static bool scriptName(const std::string& name) {
    return endsWithI(name, ".lua") || endsWithI(name, ".hx") || endsWithI(name, ".hscript") || endsWithI(name, ".hxs");
}
static std::string pagedGhxShortfall(const SongEntry& e, const std::string& baseDir, const Chart& c) {
    try {
        ghxMinScrollMultiplier(c);  // the events it cannot play: why it refuses
    } catch (const std::exception& ex) {
        return ex.what();
    }
    // A chart that asks for its scripts paged (song.ghxPagedScripts: they
    // were written for the paged reader) is played so, its scripts running.
    if (ghxScriptOptIn(c)) return "";
    for (const vfs::Entry& f : vfs::list(e.dataDir))
        if (!f.dir && scriptName(f.name)) return "the song's script " + f.name;
    std::vector<std::string> roots = e.assetRoots;
    if (roots.empty() && !e.modRoot.empty()) roots.push_back(e.modRoot);
    if (!baseDir.empty()) roots.push_back(baseDir + "mods/");
    for (const std::string& r : roots)
        for (const vfs::Entry& f : vfs::list(r + "scripts"))
            if (!f.dir && scriptName(f.name)) return "the script scripts/" + f.name;
    auto scriptOf = [&](const std::string& rel) {
        for (const std::string& r : roots)
            for (const char* ext : {".lua", ".hx", ".hscript", ".hxs"})
                if (vfs::isFile(r + rel + ext)) return true;
        return false;
    };
    std::vector<std::string> names;
    if (!c.stage.empty()) names.push_back("stages/" + c.stage);
    for (const std::string* who : {&c.player, &c.opponent, &c.gf})
        if (!who->empty()) names.push_back("characters/" + *who);
    for (size_t i = 1; i < c.noteTypes.size(); ++i) names.push_back("custom_notetypes/" + c.noteTypes[i]);
    for (const psych::ChartEvent& ev : c.events) names.push_back("custom_events/" + ev.name);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    for (const std::string& n : names)
        if (scriptOf(n)) return "the script " + n;
    return "";
}
#endif

// Play split charts together: the song's charts (the one picked first, then
// the others by name, each file once) put together (layeredChartFile). ""
// when the song has one chart or they cannot be (err).
static std::string layeredChart(const SongEntry& e, size_t picked, const std::string& cache, std::vector<std::string>& parts,
                                std::string& err) {
    parts.clear();
    parts.push_back(e.chartPaths[picked]);
    std::vector<std::string> rest;
    for (size_t i = 0; i < e.chartPaths.size(); ++i)
        if (i != picked && !e.chartPaths[i].empty() && std::find(parts.begin(), parts.end(), e.chartPaths[i]) == parts.end() &&
            std::find(rest.begin(), rest.end(), e.chartPaths[i]) == rest.end())
            rest.push_back(e.chartPaths[i]);
    std::sort(rest.begin(), rest.end(), [](const std::string& a, const std::string& b) { return toLower(a) < toLower(b); });
    parts.insert(parts.end(), rest.begin(), rest.end());
    if (parts.size() < 2) {
        parts.clear();
        return {};
    }
    uint64_t notes = 0;
    bool made = false;
    const std::string out = layeredChartFile(parts, cache, err, &notes, &made);
    if (out.empty()) parts.clear();
    else if (made)
        std::printf("[split charts] %zu charts of %s played together (%s notes)\n", parts.size(), e.title.c_str(),
                    std::to_string(notes).c_str());
    return out;
}

Prepared Library::prepare(const SongEntry& eBase, const std::string& diff, bool mirror, bool extraKeys, bool forceAutoChart,
                          const std::string& chartFile, bool pagedGhx, const Chart* chart, const std::string& layerCache, bool residentEditor) {
    (void)residentEditor;
    // The audio of the difficulty (Inst-<diff> and so on), and a cache key
    // that tells it from the song's other difficulties (issue #275).
    const SongEntry e = songForDiff(eBase, diff);
    const std::string cacheId = eBase.diffAudio.count(diffKey(diff)) ? e.id + "|" + diffKey(diff) : e.id;
    Prepared p;
    std::vector<psych::ChartEvent> fileEvents;  // events.json's (for a .ghx read whole after all, issue #191)
    // A chart given instead of the song's own (the chart editor's preview,
    // AutoChart's and SNIFF's PLAY CHART): it is played over the song's
    // audio, whatever made the song's chart.
    const bool given = chart || !chartFile.empty();
    auto override = [&]() {
        if (chart) {
            p.chart = *chart;
            if (!extraKeys && p.chart.keys != 4) {
                // Extra keys off: 4 keys, as a JSON chart gets (lane = value % 4).
                for (Note& n : p.chart.notes) n.lane = uint16_t(n.lane % 4);
                p.chart.keys = 4;
                p.chart.sideKeys[0] = p.chart.sideKeys[1] = 0;
                p.chart.finalize(p.chart.tempo.empty() ? 120 : p.chart.tempo.front().bpm);
            }
        } else {
            std::string err;
            if (!loadChartFile(chartFile, diff, p.chart, err, {}, 0, extraKeys)) {
                p.error = err;
                return false;
            }
            p.chartPath = chartFile;
        }
        if (p.chart.title.empty()) p.chart.title = e.title;
        p.chart.difficulty = diff;
        return true;
    };
    if (e.builtin && e.def && !forceAutoChart) {
        BuiltinAudio a = builtinAudio(*e.def);
        if (given) {
            if (!override()) return p;
        } else {
            buildChart(*e.def, *a.comp, diff, p.chart);
        }
        p.inst = a.inst;
        p.voiceP = a.vp;
        p.voiceO = a.vo;
    } else if (e.autoChart || forceAutoChart) {
        int d = 1;
        if (forceAutoChart) d = diff == "Easy" ? 0 : diff == "Hard" ? 2 : 1;
        else
            for (size_t i = 0; i < e.diffs.size(); ++i)
                if (e.diffs[i] == diff) d = int(i);
        if (e.builtin && e.def) {  // the built-in songs' own audio, charted anew
            BuiltinAudio a = builtinAudio(*e.def);
            p.inst = a.inst;
            p.voiceP = a.vp;
            p.voiceO = a.vo;
        } else {
            std::lock_guard<std::mutex> lk(customMtx_);
            // A streamed copy (the menu's preview) does not hold all the samples.
            if (customInstKey_ != cacheId || !customInst_ || customInst_->stream) {
                customInstKey_ = cacheId;
                customInst_ = loadOrNull(e.inst);
            }
            customCacheKey_.clear();
            p.inst = customInst_;
            // A charted song's voices play along with the AutoChart.
            if (forceAutoChart && !e.autoChart) {
                if (!e.voices.empty()) p.voiceP = streamOrNull(e.voices);
                else {
                    p.voiceP = streamOrNull(e.voicesP);
                    p.voiceO = streamOrNull(e.voicesO);
                }
            }
        }
        if (!p.inst) { p.error = "cannot decode " + e.inst; return p; }
        // A difficulty AutoChart saved (.ghx): read, not made again.
        std::string saved;
        for (size_t i = 0; i < e.diffs.size() && i < e.chartPaths.size(); ++i)
            if (e.diffs[i] == diff && !e.chartPaths[i].empty() && !forceAutoChart) saved = e.chartPaths[i];
        if (given) {
            if (!override()) return p;
        } else if (!saved.empty()) {
            std::string err;
            p.chartPath = saved;
            if (!loadChartFile(saved, diff, p.chart, err, {}, 0, extraKeys)) {
                p.error = err;
                return p;
            }
            if (p.chart.title.empty()) p.chart.title = e.title;
            p.chart.difficulty = diff;
        } else {
            if (!kAutoChartOpen) {  // issue #114: nothing is charted by AutoChart for now
                p.error = "This song has no chart, and AutoChart is closed for now: chart it in the chart editor or SNIFF";
                return p;
            }
            AutoChartInfo info;
            const auto model = autoChartModel();  // trained on the mods' charts, when Options allow it
            if (!autoChart(p.inst->data.data(), p.inst->frames(), p.inst->channels, Mixer::kRate, d, p.chart, &info, model.get())) {
                p.error = "AutoChart found no rhythm in this audio";
                return p;
            }
            p.chart.title = e.title;
            p.chart.difficulty = diff;
            p.chart.autoCharted = true;  // the shame watermark (issue #36)
        }
    } else {
        // The difficulty by its name; in any letter case when no name is
        // exactly it (a Psych week's "Hard" is a song's hard chart).
        size_t idx = e.diffs.size();
        for (size_t i = 0; i < e.diffs.size(); ++i)
            if (e.diffs[i] == diff) idx = i;
        for (size_t i = 0; i < e.diffs.size() && idx == e.diffs.size(); ++i)
            if (equalsI(e.diffs[i], diff)) idx = i;
        if (idx == e.diffs.size() && !given && !diff.empty()) {
            auto wanted = songPathName(diff);
            const auto prefix = songPathName(e.songKey) + "-";
            if (wanted.rfind(prefix, 0) == 0) wanted.erase(0, prefix.size());
            for (size_t i = 0; i < e.diffs.size(); ++i)
                if (songPathName(e.diffs[i]) == wanted) { idx = i; break; }
        }
        if (idx == e.diffs.size()) idx = 0;
        if (idx >= e.chartPaths.size() && !given) { p.error = "no chart for difficulty " + diff; return p; }
        if (given) {
            if (!override()) return p;
        } else {
            std::string meta;
            if (!e.metaPath.empty()) readTextFile(e.metaPath, meta);
            std::string err;
            p.chartPath = e.chartPaths[idx];
            std::printf("[chart-selection] %s -> %s\n", (idx < e.diffs.size() ? e.diffs[idx] : diff).c_str(), p.chartPath.c_str());
            // What is read: the chart picked, or all of the song's together.
            std::string from = p.chartPath;
            if (!layerCache.empty()) {
                p.layeredFile = layeredChart(e, idx, layerCache, p.layered, p.layerError);
                if (!p.layeredFile.empty()) from = p.layeredFile;
                else if (!p.layerError.empty()) std::printf("[split charts] %s: %s\n", e.title.c_str(), p.layerError.c_str());
            }
            bool loaded = false;
#ifdef GH_ENABLE_GHX
            // Paged, each record a note, up to what the paged reader admits.
            // Past it (the charts made in SNIFF: trillions of notes listed),
            // and what it does not take (mirror, records not in time order),
            // read whole when the chart can be: run by run past ten million
            // records (ghx_listed.hpp).
            std::string pagedWhy;
            const bool wrStream=endsWithI(from,".ghx5wr");
            if ((wrStream && !residentEditor) || (pagedGhx && hasGhxExtension(from) && !mirror &&
#ifdef GH_GXT_TRIAL
                !endsWithI(from, ".gxt.ghx") &&
#endif
                !isSplitGhxFile(from) &&  // a split .ghx: read whole (ghx_split.hpp)
                ghxDeclaredNotes(from) <= ghxDesktopAdmission().maxNotes)) {
                try {
                    auto admission=ghxDesktopAdmission();
                    if(wrStream && !std::getenv("GHX_MAX_NOTES")) admission.maxNotes=UINT64_MAX;
                    p.paged=std::make_unique<GhxGameplaySource>(from,diff,extraKeys,admission);
                    if (!p.paged->chronological()) throw std::runtime_error("Paged GHX requires globally time-ordered records");
                    p.chart=p.paged->metadata();
                    ghxMinScrollMultiplier(p.chart);
                    loaded = true;
                } catch(const std::exception& ex) {
                    pagedWhy=ex.what();p.paged.reset();p.chart=Chart();
                    if(wrStream){p.error=pagedWhy;return p;}
                }
            }
#endif
            if (!loaded && !loadChartFile(from, diff, p.chart, err, meta, 0, extraKeys)) {
#ifdef GH_ENABLE_GHX
                if (!pagedWhy.empty()) err = pagedWhy + "; " + err;
#endif
                p.error = err;
                return p;
            }
            if (p.chart.title.empty()) p.chart.title = e.title;
            p.chart.difficulty = idx < e.diffs.size() ? e.diffs[idx] : diff;
        }
        // Psych keeps events in a separate events.json next to the charts.
        const auto isDiffEvents = [&](const std::string& fn) {
            return fn.size() > 12 && equalsI(fn.substr(0, 7), "events-") && equalsI(fn.substr(fn.size() - 5), ".json") &&
                   diffKey(fn.substr(7, fn.size() - 12)) == diffKey(diff);
        };
        bool hasOwnEvents = false;
        if (!given)
            for (const fs::path& f : listDir(toPath(e.dataDir), false))
                if (isDiffEvents(pathStr(f.filename()))) hasOwnEvents = true;
        for (const fs::path& f : given ? std::vector<fs::path>{} : listDir(toPath(e.dataDir), false)) {
            const std::string fn = pathStr(f.filename());
            // events-<diff>.json is the difficulty's own (issue #275); it stands in for events.json.
            const bool own = isDiffEvents(fn);
            if (own ? false : (!equalsI(fn, "events.json") || hasOwnEvents)) continue;
            if (!p.eventsPath.empty()) p.ambiguousEvents = true;
            p.eventsPath = pathStr(f);
            p.eventsHash.clear();
            std::string evText;
            if (readTextFile(p.eventsPath, evText)) {
                Sha256 hash;
                hash.update(evText.data(), evText.size());
                p.eventsHash = hash.finishHex();
#ifdef GH_ENABLE_GHX
                if(p.paged) {
                    json::Document events;
                    if(!events.parse(evText)) {p.error="Paged GHX: malformed external events.json";p.paged.reset();return p;}
                }
#endif
                const size_t had = p.chart.events.size();
                psych::parseEvents(evText, p.chart.events);
                fileEvents.insert(fileEvents.end(), p.chart.events.begin() + std::ptrdiff_t(had), p.chart.events.end());
                std::stable_sort(p.chart.events.begin(), p.chart.events.end(),
                                 [](const psych::ChartEvent& a, const psych::ChartEvent& b) { return a.timeMs < b.timeMs; });
            }
        }
        {
            std::lock_guard<std::mutex> lk(customMtx_);
            if (customCacheKey_ != cacheId) {
                customCacheKey_ = cacheId;
                if (customInstKey_ != cacheId) customInst_ = streamOrNull(e.inst);
                customInstKey_ = cacheId;
                customVoices_ = streamOrNull(e.voices);
                customVp_ = streamOrNull(e.voicesP);
                customVo_ = streamOrNull(e.voicesO);
            }
            p.inst = customInst_;
            if (customVp_ || customVo_) {
                p.voiceP = customVp_;
                p.voiceO = customVo_;
            } else {
                p.voiceP = customVoices_;  // one shared vocal track: muted on any miss
            }
        }
    }
    if (mirror) {
        p.chart.mirror();
        // Input, camera focus and vocal buses follow the mirrored lanes.
        // Scene slots stay in chart order. PlayState routes input to dad.
        std::swap(p.chart.player, p.chart.opponent);
#ifdef GH_ENABLE_GHX
        if (p.paged && p.chart.explicitWr) p.paged->mirrorWr();
#endif
        if (p.voiceO) std::swap(p.voiceP, p.voiceO);
    }
#ifdef GH_ENABLE_GHX
    if (p.paged) {
        // Issue #191: scripts and events the paged reader leaves out - the
        // chart read whole instead, everything played as from its JSON.
        // When it cannot be (more different notes than a chart read whole
        // holds), paged all the same: the song's scripts run (as for a chart
        // that asks for them, ghxPagedScripts) and the events past its list
        // are passed by with a note on screen, not refused.
        if (const std::string why = pagedGhxShortfall(e, baseDir_, p.chart); !why.empty()) {
            std::string meta, werr;
            if (!e.metaPath.empty()) readTextFile(e.metaPath, meta);
            Chart whole;
            if (loadChartFile(p.layeredFile.empty() ? p.chartPath : p.layeredFile, diff, whole, werr, meta, 0, extraKeys)) {
                if (whole.title.empty()) whole.title = e.title;
                whole.difficulty = diff;
                whole.events.insert(whole.events.end(), fileEvents.begin(), fileEvents.end());
                std::stable_sort(whole.events.begin(), whole.events.end(),
                                 [](const psych::ChartEvent& a, const psych::ChartEvent& b) { return a.timeMs < b.timeMs; });
                std::printf("[ghx] %s read whole (%s)\n", p.chartPath.c_str(), why.c_str());
                p.chart = std::move(whole);
                p.paged.reset();
            } else {
                std::printf("[ghx] %s paged with its scripts (%s; read whole: %s)\n", p.chartPath.c_str(), why.c_str(), werr.c_str());
                auto& extras = p.chart.songExtras;
                const auto at = std::find_if(extras.begin(), extras.end(), [](const auto& kv) { return kv.first == "ghxPagedScripts"; });
                if (at != extras.end()) at->second = "true";
                else extras.emplace_back("ghxPagedScripts", "true");
                p.pagedLenient = true;
            }
        }
    }
    if (p.paged) {
        try {ghxMinScrollMultiplier(p.chart, p.pagedLenient);}
        catch(const std::exception& ex){p.error=ex.what();p.paged.reset();return p;}
        if (!p.paged->count()) {p.error="chart has no notes";return p;}
        if (!p.inst && !p.voiceP && !p.voiceO) {p.error="Paged GHX requires playable audio";return p;}
    } else
#endif
    if (p.chart.notes.empty()) { p.error = "chart has no notes"; return p; }
    p.ok = true;
    return p;
}

Prepared Library::reloadAudio(const SongEntry& e) {
    Prepared p;
    if (e.builtin && e.def) {
        const auto a = builtinAudio(*e.def);
        p.inst = a.inst;
        p.voiceP = a.vp;
        p.voiceO = a.vo;
    } else {
        std::lock_guard<std::mutex> lk(customMtx_);
        customInstKey_ = customCacheKey_ = e.id;
        customInst_ = streamOrNull(e.inst);
        customVoices_ = streamOrNull(e.voices);
        customVp_ = streamOrNull(e.voicesP);
        customVo_ = streamOrNull(e.voicesO);
        p.inst = customInst_;
        if (customVp_ || customVo_) {
            p.voiceP = customVp_;
            p.voiceO = customVo_;
        } else {
            p.voiceP = customVoices_;
        }
    }
    p.ok = p.inst != nullptr;
    if (!p.ok) p.error = "cannot decode " + e.inst;
    return p;
}

PcmPtr Library::preview(const SongEntry& e, double startFraction) {
    if (e.builtin && e.def) return builtinAudio(*e.def).inst;
    std::lock_guard<std::mutex> lk(customMtx_);
    if (customInstKey_ != e.id) {
        // Only the instrumental is needed for a preview; prepare() loads voices.
        // The menu plays it from 30% in (or its start): decoded from there first.
        customInstKey_ = e.id;
        customCacheKey_.clear();
        customInst_ = streamOrNull(e.inst, startFraction);
    }
    return customInst_;
}

Library::ListenTracks Library::listen(const SongEntry& e, double startFraction) {
    ListenTracks t;
    if (e.builtin && e.def) {
        const BuiltinAudio a = builtinAudio(*e.def);
        t.inst = a.inst;
        t.vp = a.vp;
        t.vo = a.vo;
        return t;
    }
    t.inst = preview(e, startFraction);
    if (!e.voices.empty()) t.vp = streamOrNull(e.voices, startFraction);
    else {
        t.vp = streamOrNull(e.voicesP, startFraction);
        t.vo = streamOrNull(e.voicesO, startFraction);
    }
    return t;
}

PcmPtr Library::menuMusic(double* loopSec) {
    std::lock_guard<std::mutex> lk(menuMtx_);
    if (!menu_) {
        auto comp = compose(menuTheme(), true);
        auto p = std::make_shared<Pcm>();
        p->channels = 2;
        p->data = std::move(comp->inst);
        menu_ = p;
        menuLoop_ = comp->loopSec;
    }
    if (loopSec) *loopSec = menuLoop_;
    return menu_;
}

}  // namespace gh
