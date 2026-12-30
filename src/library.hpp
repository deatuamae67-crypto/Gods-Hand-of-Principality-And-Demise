// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Song library: the built-in songs plus any FNF-style songs found in the
// `songs/` and `mods/` folders next to the executable.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "audio.hpp"
#include "chart.hpp"
#include "composer.hpp"
#include "song_scan.hpp"
#ifdef GH_ENABLE_GHX
#include "ghx_paged.hpp"
#endif

namespace gh {

struct Prepared {
    bool ok = false;
    std::string error;
    Chart chart;
    std::string chartPath;  // the file the chart came from ("" for a built-in song or an AutoChart)
    PcmPtr inst, voiceP, voiceO;
#ifdef GH_ENABLE_GHX
    std::unique_ptr<GhxGameplaySource> paged;
#endif
    // Options > Play split charts together (Threadripper's Run Split Charts):
    // the song's charts played at once, layered - the files, the one picked
    // first ("" when the option is off or the song has one chart).
    std::vector<std::string> layered;
    std::string layeredFile;  // all of them put together (a .ghx in the cache), what is read
    std::string layerError;   // why they could not be put together (the chart picked is played alone)
    // Snapshot the bytes actually parsed, before an editor can change them.
    std::string eventsPath, eventsHash;
    bool ambiguousEvents = false;
    // Issue #191: a .ghx played page by page although its song has scripts
    // or events past the paged list (too big to read whole): its scripts
    // run, and any event that leaves the notes be plays.
    bool pagedLenient = false;
};

class Library {
public:
    // progress: shown while .zip mods unpack (they can take a while);
    // looking: each mod folder as its songs are looked for, and how far (0..1).
    void scan(const std::string& baseDir, const std::function<void(const std::string&, double)>& progress = {},
              const std::function<void(const std::string&, double)>& looking = {});
    const std::vector<SongEntry>& songs() const { return songs_; }
    const SongEntry* find(const std::string& id) const;
    int customCount() const { return customCount_; }
    const std::string& report() const { return report_; }
    const std::string& installReport() const { return installReport_; }
    // Every folder of the enabled mods that holds assets (images/, characters/,
    // stages/, sounds/, music/, videos/, shaders/, fonts/), its own mod's
    // first: a song looks there for what its own folders do not have, since
    // mods reuse each other's assets.
    std::vector<std::string> sharedAssetRootsFor(const SongEntry& e) const { return sharedRootsFor(assets_, e); }
    // The editors: every mod's asset folders by mod (its folder in mods/), and all of them.
    const std::map<std::string, std::vector<std::string>>& packRoots() const { return assets_.packRoots; }
    const std::vector<std::string>& allAssetRoots() const { return assets_.sharedRoots; }

    // Heavy work (decoding, composing, parsing). Thread-safe.
    // extraKeys = false: every chart gets 4 keys (Options, Extra keys).
    // forceAutoChart: a chart made from the song's audio even when it has charts.
    // chartFile: this chart instead of the song's own (the chart editor's
    // preview: its notes and events as they are, so events.json is not read).
    // layerCache: Play split charts together - every chart of the song (each
    // of its difficulties: the parts of a chart split in files) played at
    // once, put together in this folder once (a .ghx, kept for the next
    // time); "" plays the chart picked alone.
    Prepared prepare(const SongEntry& e, const std::string& diff, bool mirror, bool extraKeys = true, bool forceAutoChart = false,
                     const std::string& chartFile = std::string(), bool pagedGhx = false, const Chart* chart = nullptr,
                     const std::string& layerCache = std::string(), bool residentEditor = false);
    // Instrumental only, for menus; decoded from `startFraction` of it first
    // (the part played first).
    PcmPtr preview(const SongEntry& e, double startFraction = 0.3);
    // Freeplay's listening (SPACE, issue #104): the instrumental and the voices.
    struct ListenTracks {
        PcmPtr inst, vp, vo;
    };
    ListenTracks listen(const SongEntry& e, double startFraction);
    // The song's audio read again from its files, the chart left alone (the
    // chart editor's Reload audio).
    Prepared reloadAudio(const SongEntry& e);

    // Menu music (composed once).
    PcmPtr menuMusic(double* loopSec);

private:
    struct BuiltinAudio {
        std::string id;
        std::shared_ptr<Composition> comp;
        PcmPtr inst, vp, vo;
    };
    BuiltinAudio builtinAudio(const SongDef& def);

    std::vector<SongEntry> songs_;
    SongScan assets_;  // the asset folders of the scan (its songs moved to songs_)
    std::string baseDir_;  // the game's folder, as scan() was given it (mods/ is in it)
    int customCount_ = 0;
    std::string report_, installReport_;
    std::mutex mtx_;
    BuiltinAudio cache_;
    std::mutex customMtx_;
    std::string customCacheKey_, customInstKey_;
    PcmPtr customInst_, customVoices_, customVp_, customVo_;
    std::mutex menuMtx_;
    PcmPtr menu_;
    double menuLoop_ = 0;
};

}  // namespace gh
