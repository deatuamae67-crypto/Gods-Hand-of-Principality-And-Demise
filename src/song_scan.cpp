// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "song_scan.hpp"
#include "vfs.hpp"
#include "thr_chart.hpp"
#include "adr_chart.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <unordered_map>

#include "autochart.hpp"
#include "basegame.hpp"
#include "mods_list.hpp"
#include "chart.hpp"
#include "bigit_chart.hpp"
#include "chart_binary.hpp"
#include "count_charts.hpp"
#include "chart_stream.hpp"
#include "ghx_chart.hpp"
#include "common.hpp"
#include "zst_file.hpp"
#include "flp_import.hpp"
#include "json.hpp"
#include "scene.hpp"
#include "media_files.hpp"

namespace gh {

namespace fs = std::filesystem;

namespace {

fs::path toPath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

std::string pathStr(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

// What a folder holds, a mod's zips too (vfs.hpp: a mod read inside its zips).
std::vector<fs::path> listDir(const fs::path& dir, bool wantDirs) {
    std::vector<fs::path> out;
    if (dir.empty()) return out;
    for (const vfs::Entry& e : vfs::list(pathStr(dir)))
        if (e.dir == wantDirs) out.push_back(dir / toPath(e.name));
    std::sort(out.begin(), out.end());
    return out;
}

// Every sound format (issue #219): Inst.m4a, Voices.opus... play too.
bool isAudioExt(const std::string& lowerName) { return isSongAudioName(lowerName); }

uint32_t colorFor(const std::string& s) {
    static const uint32_t palette[] = {0xB48CDC, 0x8CC8DC, 0xDCA08C, 0x8CDCA0, 0xDC8CB4, 0xC8DC8C, 0x8CA0DC, 0xDCC88C};
    uint32_t h = 2166136261u;
    for (char c : s) h = (h ^ uint8_t(c)) * 16777619u;
    return palette[h % 8];
}

int diffOrder(const std::string& d) {
    const std::string l = toLower(d);
    if (l == "easy") return 0;
    if (l == "normal") return 1;
    if (l == "hard") return 2;
    return 3;
}

// Letters and digits only, lower case: "Ntuzongere_Kugaruka" == "ntuzongere-kugaruka".
std::string fuzzyKey(std::string_view s) {
    std::string r;
    for (char c : s)
        if (std::isalnum((unsigned char)c)) r += char(std::tolower((unsigned char)c));
    return r;
}

// Like fuzzyKey, but keeps non-Latin letters ("生𤯨 V2" -> "生𤯨v2").
std::string groupKey(std::string_view s) {
    std::string r;
    for (char c : s)
        if (std::isalnum((unsigned char)c) || (unsigned char)c >= 0x80) r += char(std::tolower((unsigned char)c));
    return r;
}

void appendUnique(std::vector<std::string>& to, const std::vector<std::string>& more) {
    for (const std::string& s : more)
        if (std::find(to.begin(), to.end(), s) == to.end()) to.push_back(s);
}

fs::path childDirI(const fs::path& dir, std::string_view name) {
    for (const fs::path& d : listDir(dir, true))
        if (equalsI(pathStr(d.filename()), name)) return d;
    return {};
}

constexpr int kMaxDepth = 8;  // folders below the mod folder that are searched

// Folders that never hold playable charts.
bool skipFolder(const std::string& name) {
    static const char* names[] = {"musical-conversions", "source-duplicates", "manifest", "images", "characters",
                                  "stages", "scripts", "custom_events", "custom_notetypes", "shaders", "videos",
                                  "sounds", "music", "fonts", "weeks", "patterns", "replays", "dialogue", "obj"};
    const std::string l = toLower(name);
    if (l.empty() || l[0] == '.') return true;
    for (const char* n : names)
        if (l == n) return true;
    return false;
}

// Folders of data/ that hold no song: data/characters/, data/stages/...
bool notSongFolder(const std::string& name) {
    static const char* names[] = {"characters", "stages", "weeks", "dialogue", "scripts", "custom_events",
                                  "custom_notetypes", "notetypes", "events", "shaders", "images", "ui"};
    const std::string l = toLower(name);
    if (l.empty() || l[0] == '.') return true;
    for (const char* n : names)
        if (l == n) return true;
    return false;
}

// ---- telling charts from the other .json files of a mod

bool chartName(const std::string& lowerName) {
    return endsWithI(lowerName, ".json") && lowerName != "mod.json" && lowerName != "pack.json" &&
           lowerName.find("events") == std::string::npos && lowerName.find("-metadata") == std::string::npos &&
           lowerName.rfind("autochart-", 0) != 0 && lowerName.find(".pfm.") == std::string::npos;
}

// Every chart format has one of these keys ("bpm" or "song" alone are also
// in title screen and freeplay files).
bool hasChartKey(std::string_view s) {
    static const char* keys[] = {"\"notes\"", "\"sectionNotes\"", "\"scrollSpeed\"", "\"mustHitSection\"", "\"strumLines\""};
    for (const char* k : keys)
        if (s.find(k) != std::string_view::npos) return true;
    return false;
}

// A chart, not a character, stage, week, dialogue or title screen file. The
// first bytes tell for nearly every chart; one that starts with a long list
// of events is looked at further in and at its end.
bool chartContent(const fs::path& f) {
    // A mod's file read inside its zip too, unpacked only as far as needed
    // (2.9.2: a start unpacked each big chart of a pack into the cache to
    // read these few bytes, gigabytes of them, the screen black meanwhile).
    const std::string p = pathStr(f);
    constexpr size_t kFirst = 4096, kWin = 96 * 1024;
    std::string head;
    vfs::readHead(p, head, kFirst);
    if (hasChartKey(head)) return true;
    if (head.size() < kFirst) return false;
    vfs::readHead(p, head, kFirst + kWin);
    if (hasChartKey(head)) return true;
    uint64_t size = 0;
    if (head.size() < kFirst + kWin || !vfs::fileSize(p, size) || size <= kFirst + kWin) return false;
    // A long list of events first: its end (a zip's entry read through once, nothing written).
    std::string none, tail;
    return vfs::readEnds(p, 0, kWin, none, tail) && hasChartKey(tail);
}

// A count chart's name: God's Hand's .ghn, R-Slice's .raid, the iutk
// engine's .bin (FNC1), threadripper's .thr (and .thr.zst), ADR Engine's .adr, .tbl,
// .adrc, .adrcbin, .adrcx, .adrcbinf and FNFEBIN .bin and .bin.zst - each
// read for what it holds.
bool countChartName(const std::string& lowerName) {
    return endsWithI(lowerName, kCountChartExt) || endsWithI(lowerName, kAutoChartExt) || endsWithI(lowerName, ".raid") ||
           endsWithI(lowerName, ".bin") || thrBundleName(lowerName) || adrChartName(lowerName);
}

// God's Hand's old own charts (issue #114): turned into .ghx beside them
// when a song is found - or played as they are when a .ghx cannot list
// every note of them (issue #118).
bool legacyOwnName(const std::string& lowerName) {
    return endsWithI(lowerName, kBinaryChartExt) || endsWithI(lowerName, kBigitChartExt) ||
           endsWithI(lowerName, kCountChartExt) || endsWithI(lowerName, kAutoChartExt);
}

// Whether an old chart of the game's counts more notes than a .ghx listed
// before 2.8.0 (a billion: issue #118), as found for the file as it is (its
// size and time): -1 not known yet. Kept
// between runs in the chart cache's folder (issue #123: reading every old
// chart again took seconds at each start, 3.3 s for the "charts made in
// sniff" pack), a line a chart: size, time, 0 or 1, path.
struct PastGhxSeen {
    uint64_t size = 0;
    int64_t time = 0;
    bool past = false;
};
std::mutex g_pastGhxMtx;
std::unordered_map<std::string, PastGhxSeen> g_pastGhx;
std::string g_pastGhxFrom;  // the cache folder read into g_pastGhx
constexpr const char* kPastGhxFile = "old-charts.txt";

int64_t timeKey(fs::file_time_type t) { return int64_t(t.time_since_epoch().count()); }

void loadPastGhxLocked() {
    const std::string dir = chartCacheDir();
    if (dir.empty() || dir == g_pastGhxFrom) return;
    g_pastGhxFrom = dir;
    std::ifstream in(toPath(dir + kPastGhxFile), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        char* p = line.data();
        char* e = nullptr;
        PastGhxSeen v;
        v.size = std::strtoull(p, &e, 10);
        if (e == p || *e != '\t') continue;
        p = e + 1;
        v.time = std::strtoll(p, &e, 10);
        if (e == p || *e != '\t' || (e[1] != '0' && e[1] != '1') || e[2] != '\t') continue;
        v.past = e[1] == '1';
        g_pastGhx.emplace(std::string(e + 3), v);  // one found while running stays
    }
}

void savePastGhxLocked() {
    const std::string dir = chartCacheDir();
    if (dir.empty()) return;
    std::error_code ec;
    fs::create_directories(toPath(dir), ec);
    const std::string file = dir + kPastGhxFile, tmp = file + ".tmp";
    {
        std::ofstream out(toPath(tmp), std::ios::binary | std::ios::trunc);
        for (const auto& [path, v] : g_pastGhx)
            if (path.find('\n') == std::string::npos) out << v.size << '\t' << v.time << '\t' << (v.past ? 1 : 0) << '\t' << path << '\n';
        if (!out) return;
    }
    fs::rename(toPath(tmp), toPath(file), ec);
}

int pastGhxKnown(const std::string& key, uint64_t size, fs::file_time_type time) {
    std::lock_guard<std::mutex> lk(g_pastGhxMtx);
    loadPastGhxLocked();
    const auto it = g_pastGhx.find(key);
    return it != g_pastGhx.end() && it->second.size == size && it->second.time == timeKey(time) ? int(it->second.past) : -1;
}

void rememberPastGhx(const std::string& key, uint64_t size, fs::file_time_type time, bool past) {
    std::lock_guard<std::mutex> lk(g_pastGhxMtx);
    loadPastGhxLocked();
    PastGhxSeen& v = g_pastGhx[key];
    const PastGhxSeen now{size, timeKey(time), past};
    if (v.size == now.size && v.time == now.time && v.past == now.past) return;
    v = now;
    savePastGhxLocked();
}

// An old chart this big is not read again to check the .ghx made of it

// An old chart this big lists its notes (counts past a billion come from
// small files: a few stacks, each huge): not read to find out.
constexpr uint64_t kPastGhxCheckBytes = 8ull << 20;

bool oldChartPastBillion(const fs::path& old) {
    const std::string key = pathStr(old);
    uint64_t size = 0;
    fs::file_time_type time{};
    if (!vfs::fileSize(key, size) || !vfs::writeTime(key, time) || size > kPastGhxCheckBytes) return false;
    const int known = pastGhxKnown(key, size, time);
    if (known >= 0) return known == 1;
    Chart c;
    std::string err;
    const bool past = loadChartFile(key, "Normal", c, err) && c.playerNotes + c.opponentNotes > Count(kGhxMaxNotes);
    rememberPastGhx(key, size, time, past);
    return past;
}

// A .ghx listing past a billion notes (revision 3, issue #124).
bool ghxListsPastBillion(const fs::path& ghx) {
    unsigned char h[8] = {};
    if (zst::isPackedChart(pathStr(ghx))) {  // packed with Zstandard: its first frame
        zst::File z;
        std::string err;
        if (!z.open(pathStr(ghx), err) || !z.read(0, h, 8, err)) return false;
    } else {
        std::string head;  // a mod's file read inside its zip too
        if (!vfs::readHead(pathStr(ghx), head, 8) || head.size() != 8) return false;
        std::memcpy(h, head.data(), 8);
    }
    return h[4] == 3 && h[5] == 0 && h[6] == 0 && h[7] == 0;
}

// One chart a name (2.9.0): every format the game reads is played as it is
// - none is made into another when a song is found - and of a chart saved
// in several of them, the newest file is the one played: two within 2 s of
// each other (the JSON and the .ghx the chart editor saves beside it; FAT's
// times, in steps of 2 s) go by this order, the game's formats of before
// first, as main's library has them (a .ghx or GHXS never hides one of
// those, a JSON gives way to them). iutk's .bin and R-Slice's .raid (four
// lanes a side, no holds) give way to any other format of the name, a GHXS
// to the .ghx of its name; a .thr of several charts (a song's
// difficulties) is always read.
}  // namespace
int chartFormatRank(const std::string& name) {
    static constexpr const char* kOrder[] = {".ghn",  ".ghac",     ".ghc",     ".ghb",    ".ghx",   ".ghxs",
                                             ".json", ".thr",      ".adr",     ".tbl",    ".adrcbinf", ".adrcbin",
                                             ".adrcx", ".adrc",    ".bin.zst", ".bin",    ".raid"};
    static_assert(kLastOldRank == 3 && kGhxRank == 4 && kGhxsRank == 5 && kJsonRank == 6 && std::size(kOrder) == size_t(kRankCount));
    if (endsWithI(name, ".ghx5wr") || endsWithI(name, ".ghx5d") || zst::isPackedChart(name)) return kGhxRank;  // a .ghx packed with Zstandard, read where it is
    if (thrPackedName(name)) return chartFormatRank(zst::unpackedName(name));  // a .thr.zst (issue #246): as its .thr
    for (size_t i = 0; i < std::size(kOrder); ++i)
        if (endsWithI(name, kOrder[i])) return int(i);
    return int(std::size(kOrder));
}
namespace {

// A chart's name without its format: x for x.ghx, x.json and x.ghx.zst (a
// .ghx packed with Zstandard), x.bin.zst (ADR Engine's FNFEBIN packed) and
// x.thr.zst (threadripper's packed, issue #246).
std::string chartStem(const fs::path& c) {
    fs::path n = c.filename();
    if (zst::isPackedChart(pathStr(n)) || endsWithI(pathStr(n), ".bin.zst") || thrPackedName(pathStr(n))) n = n.stem();
    if (endsWithI(pathStr(n), ".gxt.ghx")) {
        n = n.stem().stem();
        if (endsWithI(pathStr(n), ".wr")) n = n.stem();
        return pathStr(n);
    }
    return pathStr(n.stem());
}

static std::string chartLabel(const std::string& stem, const std::string& key) {
    if (equalsI(stem, "chart") || songPathName(stem) == key) return "Normal";
    // Match the song prefix across folder/file spellings. Keep the complete
    // suffix, including spaces, when two variants end in the same word.
    for (size_t i = 1; i < stem.size(); ++i) {
        if (stem[i] != '-' && stem[i] != '_' && stem[i] != ' ') continue;
        if (songPathName(stem.substr(0, i)) != key) continue;
        const auto start = stem.find_first_not_of("-_ ", i);
        if (start != std::string::npos) return prettyName(stem.substr(start));
    }
    return prettyName(stem);
}

void keepOneChartAName(std::vector<fs::path>& charts) {
    struct Found {
        fs::path file;
        std::string stem;
        int rank = 0;
        bool lossy = false;
        fs::file_time_type at{};
    };
    std::vector<Found> named;
    std::vector<fs::path> kept;
    for (const fs::path& c : charts) {
        const std::string n = toLower(pathStr(c.filename()));
        if (thrBundleName(n) && thrPartNames(pathStr(c)).size() > 1) {
            kept.push_back(c);  // a bundle (.thr, ADR's .adr and .tbl): its charts are difficulties of their own
            continue;
        }
        Found f;
        f.file = c;
        f.stem = toLower(chartStem(c));
        f.rank = chartFormatRank(n);
        // iutk's .bin (four lanes a side, no holds); ADR Engine's FNFEBIN .bin keeps them
        f.lossy = (endsWithI(n, ".bin") && adrChartKind(pathStr(c)) != AdrChartKind::FnfBin) || endsWithI(n, ".raid");
        vfs::writeTime(pathStr(c), f.at);  // a zip's entry: the time the zip gives it
        named.push_back(std::move(f));
    }
    std::stable_sort(named.begin(), named.end(), [](const Found& a, const Found& b) { return a.stem < b.stem; });
    for (size_t i = 0, j; i < named.size(); i = j) {
        j = i + 1;
        while (j < named.size() && named[j].stem == named[i].stem) ++j;
        // A .ghx beside an old chart of the game's counting past a billion
        // notes is that chart only when it lists them all (revision 3): one
        // listing fewer is a copy 2.8.0's test builds made, each stack once
        // (issue #118) - the old chart is played, every note counted.
        bool hasGhx = false, hasOld = false;
        for (size_t k = i; k < j; ++k) {
            hasGhx = hasGhx || named[k].rank == kGhxRank;
            hasOld = hasOld || named[k].rank <= kLastOldRank;
        }
        if (hasGhx && hasOld) {
            bool past = false;
            for (size_t k = i; k < j && !past; ++k)
                if (named[k].rank <= kLastOldRank) past = oldChartPastBillion(named[k].file);
            if (past)
                for (size_t k = i; k < j; ++k)
                    if (named[k].rank == kGhxRank && !ghxListsPastBillion(named[k].file)) named[k].lossy = true;  // never played while the old one is there
        }
        // A read-only GHXS (made from a .ghx by GHX's own tools) gives way
        // to the .ghx of its name.
        if (hasGhx)
            for (size_t k = i; k < j; ++k)
                if (named[k].rank == kGhxsRank) named[k].lossy = true;
        bool lossless = false;
        for (size_t k = i; k < j; ++k) lossless = lossless || !named[k].lossy;
        fs::file_time_type newest = fs::file_time_type::min();
        for (size_t k = i; k < j; ++k)
            if (!(lossless && named[k].lossy)) newest = std::max(newest, named[k].at);
        const Found* best = nullptr;
        for (size_t k = i; k < j; ++k) {
            const Found& f = named[k];
            if (lossless && f.lossy) continue;
            if (newest - f.at > std::chrono::seconds(2)) continue;
            if (!best || f.rank < best->rank) best = &f;
        }
        if (best) kept.push_back(best->file);
    }
    // In the order they were found (the folder's), as before.
    std::vector<fs::path> ordered;
    for (const fs::path& c : charts)
        if (std::find(kept.begin(), kept.end(), c) != kept.end()) ordered.push_back(c);
    charts.swap(ordered);
}

// A chart in one of the game's formats besides Psych's JSON, as a song's
// folder lists them: a .ghx (packed with Zstandard too), the game's formats
// of before, another engine's count chart.
bool otherChartFile(const fs::path& f) {
    const std::string n = toLower(pathStr(f.filename())), p = pathStr(f);
    if (hasGhxExtension(n)) return isGhxChart(p);
    if (endsWithI(n, kBinaryChartExt)) return isBinaryChart(p);
    if (legacyOwnName(n)) return isLegacyOwnChart(p);
    if (countChartName(n)) return isCountChart(p);
    return false;
}

bool looksLikeChart(const fs::path& f, ChartPeek& pk);

// The charts in a folder of loose ones (or a song's songs/<song>/): its JSON
// charts, as before, and the game's own formats - a .ghx (packed with
// Zstandard too) and the formats of before - one a name when a chart is
// there in two (issue #187: a .ghx kept, its JSON deleted, is still a
// chart; one beside its JSON is offered once).
std::vector<fs::path> chartsIn(const fs::path& dir) {
    std::vector<fs::path> out;
    bool own = false;
    for (const fs::path& f : listDir(dir, false)) {
        const std::string n = toLower(pathStr(f.filename()));
        ChartPeek pk;
        if (endsWithI(n, ".json")) {
            if (looksLikeChart(f, pk)) out.push_back(f);
        } else if (n.find("autochart-") != std::string::npos || endsWithI(n, kAutoChartExt)) {
            continue;  // AutoChart's, saved beside its song's audio: that song's (addSavedAutoCharts)
        } else if ((hasGhxExtension(n) || endsWithI(n, kBinaryChartExt) || legacyOwnName(n)) && otherChartFile(f)) {
            out.push_back(f);
            own = true;
        }
    }
    if (own) keepOneChartAName(out);
    return out;
}

// A chart: Psych JSON, a .ghx (which may be the only one there: a chart of a
// billion notes kept without its JSON), one of the game's formats of before
// or another engine's count chart.
bool hasChartFile(const fs::path& dir) {
    for (const fs::path& f : listDir(dir, false)) {
        const std::string n = toLower(pathStr(f.filename()));
        if (hasGhxExtension(n)) { if (isGhxChart(pathStr(f))) return true; continue; }
        if (countChartName(n)) {
            if (isCountChart(pathStr(f))) return true;
            continue;
        }
        if (endsWithI(n, kBigitChartExt)) {
            if (isBigitChart(pathStr(f))) return true;
            continue;
        }
        if (endsWithI(n, kBinaryChartExt) ? isBinaryChart(pathStr(f)) : chartName(n) && chartContent(f)) return true;
    }
    return false;
}

bool hasAudio(const fs::path& dir) {
    for (const fs::path& f : listDir(dir, false))
        if (isAudioExt(toLower(pathStr(f.filename())))) return true;
    return false;
}

fs::path codenameCharts(const fs::path& songDir);

// A content root holds data/<song>/ charts or songs/<song>/ audio (a Psych mod
// folder, or the assets/ folder of a full game build; Codename Engine's
// songs/<song>/charts/ too).
bool isContentRoot(const fs::path& d) {
    const fs::path data = childDirI(d, "data");
    for (const fs::path& s : listDir(data, true)) {
        const std::string n = pathStr(s.filename());
        if (equalsI(n, "songs") || (!notSongFolder(n) && hasChartFile(s))) return true;
    }
    for (const fs::path& s : listDir(childDirI(d, "songs"), true))
        if (hasAudio(s) || hasChartFile(s) || !codenameCharts(s).empty()) return true;
    return false;
}

// Folders of a mod holding assets that other mods may use: any folder with
// images/, characters/, stages/, sounds/, music/, videos/, shaders/ or fonts/
// (a Psych mod, a game build's assets/shared/, a week library...).
void collectAssetRoots(const fs::path& d, int depth, std::vector<std::string>& out) {
    static const char* kinds[] = {"images", "characters", "stages", "sounds", "music", "videos", "shaders", "fonts"};
    const std::vector<fs::path> kids = listDir(d, true);
    bool has = false;
    for (const fs::path& k : kids) {
        const std::string n = toLower(pathStr(k.filename()));
        for (const char* kind : kinds)
            if (n == kind) has = true;
    }
    if (has) out.push_back(pathStr(d) + "/");
    if (depth >= 6) return;
    for (const fs::path& k : kids) {
        const std::string n = toLower(pathStr(k.filename()));
        if (skipFolder(n) || n == "data" || n == "songs") continue;
        collectAssetRoots(k, depth + 1, out);
    }
}

// A folder searched for loose charts and audio, and the content root it sits
// in (whose assets its songs use), if any.
struct LooseDir {
    fs::path dir, root;
};
// A content root, and for one found inside another, that one.
struct Root {
    fs::path dir, outer;
};

void findRoots(const fs::path& d, int depth, std::vector<std::pair<fs::path, int>>& roots, std::vector<LooseDir>& loose) {
    if (isContentRoot(d)) {
        roots.push_back({d, depth});
        return;
    }
    loose.push_back({d, {}});
    if (depth >= 6) return;  // e.g. <mod>/export/release/windows/bin/assets/ of a source tree
    for (const fs::path& s : listDir(d, true))
        if (!skipFolder(pathStr(s.filename()))) findRoots(s, depth + 1, roots, loose);
}

void findInner(const fs::path& root, int depth, std::vector<Root>& inner, std::vector<LooseDir>& loose);

void innerAt(const fs::path& d, int depth, const fs::path& outer, std::vector<Root>& inner, std::vector<LooseDir>& loose) {
    if (isContentRoot(d)) {
        inner.push_back({d, outer});
        findInner(d, depth, inner, loose);
        return;
    }
    loose.push_back({d, outer});
    if (depth >= kMaxDepth) return;
    for (const fs::path& s : listDir(d, true))
        if (!skipFolder(pathStr(s.filename()))) innerAt(s, depth + 1, outer, inner, loose);
}

// What a content root holds besides its own data/ and songs/: asset
// libraries with charts of their own (a build's assets/preload/ and
// assets/shared/ next to assets/songs/), the mods/<mod>/ folders inside a
// build's mods/, chart folders such as charts/<song>/.
void findInner(const fs::path& root, int depth, std::vector<Root>& inner, std::vector<LooseDir>& loose) {
    if (depth >= kMaxDepth) return;
    for (const fs::path& c : listDir(root, true)) {
        const std::string n = pathStr(c.filename());
        if (skipFolder(n) || equalsI(n, "data") || equalsI(n, "songs")) continue;
        innerAt(c, depth + 1, root, inner, loose);
    }
}

// Is this .json a chart? Small files are parsed; huge ones are judged by
// their first and last bytes.
bool looksLikeChart(const fs::path& f, ChartPeek& pk) {
    const std::string n = toLower(pathStr(f.filename()));
    if (!chartName(n) || n.find("report") != std::string::npos) return false;
    const std::string p = pathStr(f);
    pk = peekChart(p);
    if (fileSize(p) < (4u << 20)) {
        std::string text;
        if (!readTextFile(p, text)) return false;
        json::Document d;
        if (!d.parse(text)) return false;
        const json::Value* notes = nullptr;
        if (pk.pulseForge) {  // PulseForge: a list of note objects, empty in a new project
            notes = d.get(d.root(), "notes");
            return notes && notes->type == json::Type::Array && d.size(*notes) > 0;
        }
        const json::Value* songV = d.get(d.root(), "song");
        const json::Value& sv = songV && songV->type == json::Type::Object ? *songV : d.root();
        // A loose file becomes a song of its own, so one without a single
        // note (a recovered header with only events) is left out.
        auto filled = [&](const json::Value* arr) { return arr && arr->type == json::Type::Array && d.size(*arr) > 0; };
        if (isCodenameChart(d)) {  // Codename Engine's: notes in its strum lines
            const json::Value* sl = d.get(d.root(), "strumLines");
            for (size_t i = 0; sl && sl->type == json::Type::Array && i < d.size(*sl); ++i)
                if (filled(d.get(d.at(*sl, i), "notes"))) return true;
            return false;
        }
        notes = d.get(sv, "notes");
        if (!notes) return filled(d.get(sv, "sectionNotes"));  // a lone section
        if (notes->type == json::Type::Object) {               // V-Slice: notes per difficulty
            for (size_t i = 0; i < d.size(*notes); ++i)
                if (filled(&d.valAt(*notes, i))) return true;
            return false;
        }
        if (notes->type != json::Type::Array || d.size(*notes) == 0) return false;
        if (!d.get(d.at(*notes, 0), "sectionNotes") && !d.get(d.at(*notes, 0), "mustHitSection")) return false;
        for (size_t i = 0; i < d.size(*notes); ++i)
            if (filled(d.get(d.at(*notes, i), "sectionNotes"))) return true;
        return false;
    }
    return pk.isChart;
}

// Size and a hash of the first and last 64 KB: identical copies of a chart
// in two folders are offered once.
std::string fileSignature(const fs::path& f) {
    const std::string p = pathStr(f);
    uint64_t size = 0;
    uint32_t crc = 0;
    if (vfs::entryCrc(p, size, crc))  // in a zip: its size and CRC-32 as the zip lists them, nothing read
        return std::to_string(size) + ":crc" + std::to_string(crc);
    uint64_t h = 1469598103934665603ull;
    vfs::Reader r;  // a mod's file read inside its zip too
    if (r.open(p)) {
        size = r.size();
        std::vector<char> buf(65536);
        size_t n = r.readAt(0, buf.data(), buf.size());
        for (size_t i = 0; i < n; ++i) h = (h ^ uint8_t(buf[i])) * 1099511628211ull;
        if (size > 2 * buf.size()) {
            n = r.readAt(size - buf.size(), buf.data(), buf.size());
            for (size_t i = 0; i < n; ++i) h = (h ^ uint8_t(buf[i])) * 1099511628211ull;
        }
    }
    return std::to_string(size) + ":" + std::to_string(h);
}

// "unknown-black-hole-hard-1" -> "unknown-black-hole"
std::string stripVariant(std::string stem) {
    static const char* diffs[] = {"easy", "normal", "hard", "insane", "erect", "nightmare", "extreme", "expert", "hell",
                                  "accurate", "uncompressed", "compressed", "unfinished", "backup"};
    bool changed = true;
    while (changed && !stem.empty()) {
        changed = false;
        size_t dash = stem.find_last_of("-_ ");
        if (dash == std::string::npos) break;
        const std::string tail = toLower(stem.substr(dash + 1));
        bool strip = !tail.empty() && std::all_of(tail.begin(), tail.end(), [](char c) { return std::isdigit((unsigned char)c); });
        for (const char* d : diffs) strip |= tail == d;
        if (strip && dash > 0) { stem.resize(dash); changed = true; }
    }
    return stem;
}

struct AudioSet { std::string inst, voices, voicesP, voicesO; std::map<std::string, DiffAudio> per; };
void audioFilesInto(SongEntry& e, const fs::path& dir);

AudioSet audioIn(const fs::path& dir, std::string_view preferKey = {}) {
    AudioSet a;
    std::vector<fs::path> files;
    for (const fs::path& f : listDir(dir, false))
        if (isAudioExt(toLower(pathStr(f.filename())))) files.push_back(f);
    SongEntry tmp;  // the same sorting as a song folder's, per difficulty files included (issue #275)
    audioFilesInto(tmp, dir);
    a.inst = tmp.inst; a.voices = tmp.voices; a.voicesP = tmp.voicesP; a.voicesO = tmp.voicesO; a.per = tmp.diffAudio;
    if (a.inst.empty())
        for (const fs::path& f : files)
            if (toLower(pathStr(f.stem())).rfind("inst", 0) == 0) { a.inst = pathStr(f); break; }
    if (a.inst.empty() && !preferKey.empty())
        for (const fs::path& f : files) {
            const std::string k = fuzzyKey(pathStr(f.stem()));
            if (k.find(preferKey) != std::string::npos || (!k.empty() && std::string(preferKey).find(k) == 0)) {
                a.inst = pathStr(f);
                break;
            }
        }
    return a;
}

// "Traumatism_G-Side_Inst" -> "Traumatism_G-Side" (role 1: instrumental),
// "Song (Vocals)" -> "Song" (role 2: vocals); anything else is a full mix (0).
std::string audioBase(const std::string& stem, int& role) {
    role = 0;
    std::string s = stem;
    while (!s.empty() && (s.back() == ' ' || s.back() == ')')) s.pop_back();
    const size_t sep = s.find_last_of("-_ (");
    const std::string tail = toLower(sep == std::string::npos ? s : s.substr(sep + 1));
    if (tail == "inst" || tail == "instrumental") role = 1;
    else if (tail == "voices" || tail == "vocals" || tail == "vocal" || tail == "voice" || tail == "vox") role = 2;
    if (role == 0) return trim(stem);
    s = sep == std::string::npos ? std::string() : s.substr(0, sep);
    while (!s.empty() && (s.back() == ' ' || s.back() == '-' || s.back() == '_' || s.back() == '(')) s.pop_back();
    return trim(s);
}

bool genericAudioName(const std::string& base) {
    static const char* names[] = {"inst", "instrumental", "voices", "vocals", "audio", "song", "music", "track", "untitled"};
    const std::string k = fuzzyKey(base);
    if (groupKey(base).empty()) return true;
    for (const char* n : names)
        if (k == n) return true;
    return false;
}

std::string modDisplayName(const fs::path& modDir) {
    std::string text;
    if (readTextFile(pathStr(modDir / "mod.json"), text) || readTextFile(pathStr(modDir / "pack.json"), text)) {
        json::Document d;
        if (d.parse(text)) {
            std::string n(d.strOr(d.get(d.root(), "name"), ""));
            if (!n.empty()) return n;
        }
    }
    return pathStr(modDir.filename());
}

std::vector<std::string> assetRootsOf(const fs::path& root) {
    std::vector<std::string> out{pathStr(root) + "/"};
    std::vector<fs::path> extra;
    for (const fs::path& c : listDir(root, true)) {
        const std::string n = toLower(pathStr(c.filename()));
        if (n == "data" || n == "songs" || n == "images" || n == "characters" || n == "stages") continue;
        if (!childDirI(c, "images").empty() || !childDirI(c, "sounds").empty() || !childDirI(c, "music").empty())
            extra.push_back(c);
    }
    // shared/preload first, then the week libraries.
    std::stable_sort(extra.begin(), extra.end(), [](const fs::path& a, const fs::path& b) {
        auto rank = [](const fs::path& p) {
            const std::string n = toLower(pathStr(p.filename()));
            return n == "shared" ? 0 : n == "preload" ? 1 : 2;
        };
        return rank(a) < rank(b);
    });
    for (const fs::path& c : extra) out.push_back(pathStr(c) + "/");
    return out;
}

// The song's name in V-Slice's metadata ("songName"), or "".
std::string metadataSongName(const fs::path& meta) {
    std::string text;
    json::Document d;
    if (!readTextFile(pathStr(meta), text) || !d.parse(text)) return "";
    return std::string(d.strOr(d.get(d.root(), "songName"), ""));
}

}  // namespace

std::string diffKey(std::string_view diff) {
    std::string k;
    for (char c : diff)
        if (c != ' ' && c != '-' && c != '_') k += char(std::tolower((unsigned char)c));
    return k;
}

SongEntry songForDiff(const SongEntry& e, const std::string& diff) {
    SongEntry r = e;
    const auto it = e.diffAudio.find(diffKey(diff));
    if (it == e.diffAudio.end()) return r;
    const DiffAudio& d = it->second;
    if (!d.inst.empty()) r.inst = d.inst;
    if (!d.voices.empty()) { r.voices = d.voices; r.voicesP.clear(); r.voicesO.clear(); }
    if (!d.voicesP.empty() || !d.voicesO.empty()) {
        r.voices.clear();
        if (!d.voicesP.empty()) r.voicesP = d.voicesP;
        if (!d.voicesO.empty()) r.voicesO = d.voicesO;
    }
    return r;
}

namespace {
bool isPlayerRole(const std::string& s) { return s == "player" || s == "bf" || s == "boyfriend" || s == "playable"; }
bool isOpponentRole(const std::string& s) { return s == "opponent" || s == "dad" || s == "opp" || s == "enemy"; }

// Voices-<diff>, Voices-<role>-<diff>, Voices-<diff>-<role>: true when the
// stem is a difficulty's (the difficulties being the ones that have an Inst-<diff>).
bool diffVoicesStem(const std::string& stem, const std::map<std::string, std::string>& diffs, DiffAudio& slot,
                    const std::string& p, std::string& key) {
    if (stem.rfind("voices-", 0) != 0 && stem.rfind("voices_", 0) != 0) return false;
    const std::string r = stem.substr(7);
    for (const auto& [k, raw] : diffs) {
        std::string role;
        bool hit = false;
        if (diffKey(r) == k) hit = true;
        else if (r.size() > raw.size() + 1 && r.compare(r.size() - raw.size(), raw.size(), raw) == 0 &&
                 (r[r.size() - raw.size() - 1] == '-' || r[r.size() - raw.size() - 1] == '_')) {
            role = r.substr(0, r.size() - raw.size() - 1);
            hit = true;
        } else if (r.size() > raw.size() + 1 && r.compare(0, raw.size(), raw) == 0 && (r[raw.size()] == '-' || r[raw.size()] == '_')) {
            role = r.substr(raw.size() + 1);
            hit = true;
        }
        if (!hit) continue;
        key = k;
        if (isPlayerRole(role)) slot.voicesP = p;
        else if (isOpponentRole(role)) slot.voicesO = p;
        else slot.voices = p;
        return true;
    }
    return false;
}

// The song's audio in a folder: Inst, Voices, Voices-<who> (or Voices_<who>),
// and per difficulty Inst-<diff>, Voices-<diff> (issue #275).
void audioFilesInto(SongEntry& e, const fs::path& dir) {
    std::vector<std::pair<std::string, std::string>> files;  // lowercase stem, path
    for (const fs::path& f : listDir(dir, false)) {
        if (!isAudioExt(toLower(pathStr(f.filename())))) continue;
        files.emplace_back(toLower(pathStr(f.stem())), pathStr(f));
    }
    // A difficulty is a name an Inst-<diff> exists for, next to a plain Inst.
    std::map<std::string, std::string> diffs;
    bool plainInst = false;
    for (const auto& [stem, p] : files) {
        if (stem == "inst") plainInst = true;
        else if ((stem.rfind("inst-", 0) == 0 || stem.rfind("inst_", 0) == 0) && stem.size() > 5) diffs[diffKey(stem.substr(5))] = stem.substr(5);
    }
    if (!plainInst) diffs.clear();  // Inst-erect alone is the song's only Inst
    for (const auto& [stem, p] : files) {
        if (stem == "inst") e.inst = p;
        else if (stem == "voices") e.voices = p;
        else if (!diffs.empty() && (stem.rfind("inst-", 0) == 0 || stem.rfind("inst_", 0) == 0) && stem.size() > 5) {
            e.diffAudio[diffKey(stem.substr(5))].inst = p;
        } else if (DiffAudio probe; !diffs.empty() && [&] { std::string k; const bool h = diffVoicesStem(stem, diffs, probe, p, k); if (h) { DiffAudio& d = e.diffAudio[k]; if (!probe.voices.empty()) d.voices = p; if (!probe.voicesP.empty()) d.voicesP = p; if (!probe.voicesO.empty()) d.voicesO = p; } return h; }()) {
            // stored under its difficulty
        } else if (stem.rfind("voices-", 0) == 0 || stem.rfind("voices_", 0) == 0) {
            const std::string suf = stem.substr(7);
            if (isPlayerRole(suf)) e.voicesP = p;
            else if (isOpponentRole(suf)) e.voicesO = p;
            else if (e.voicesO.empty()) e.voicesO = p;
            else if (e.voicesP.empty()) e.voicesP = p;
        } else if (e.inst.empty() && stem.rfind("inst", 0) == 0) {
            e.inst = p;  // e.g. Inst-erect.ogg when no plain Inst exists
        }
    }
}

void scanSongFolder(std::vector<SongEntry>& songs, const std::string& dirS, const std::string& audioDirS,
                    const std::string& source, const std::string& modRoot) {
    const fs::path dir = toPath(dirS);
    const std::string folder = pathStr(dir.filename());
    const std::string key = songPathName(folder);
    std::vector<fs::path> charts;
    fs::path meta, vsliceChart;
    for (const fs::path& f : listDir(dir, false)) {
        const std::string n = toLower(pathStr(f.filename()));
        if (hasGhxExtension(n)) { if (isGhxChart(pathStr(f))) charts.push_back(f); continue; }
        if (endsWithI(n, kBinaryChartExt)) {  // God's Hand's binary chart (.ghc)
            if (isBinaryChart(pathStr(f))) charts.push_back(f);
            continue;
        }
        if (legacyOwnName(n)) {  // the game's formats of before: .ghc, .ghb, .ghn, .ghac (played as they are)
            if (isLegacyOwnChart(pathStr(f))) charts.push_back(f);
            continue;
        }
        if (countChartName(n)) {  // the iutk engine's Chart.bin and other count charts
            if (isCountChart(pathStr(f))) charts.push_back(f);
            continue;
        }
        if (!endsWithI(n, ".json")) continue;
        if (n.find("-metadata") != std::string::npos) { meta = f; continue; }
        if (!chartName(n) || !chartContent(f)) continue;  // dialogue.json and the like
        if (endsWithI(n, "-chart.json")) vsliceChart = f;
        charts.push_back(f);
    }
    keepOneChartAName(charts);
    SongEntry e;
    e.title = prettyName(folder);
    e.subtitle = source;
    e.id = "custom:" + source + "/" + key;
    e.color = colorFor(e.id);
    e.modRoot = modRoot;
    e.dataDir = dirS + "/";
    e.songKey = folder;

    // Each chart a difficulty, by its name: the song's own (<song>.json,
    // chart.json) Normal, <song>-hard.ghx Hard...
    auto labelled = [&](const std::vector<fs::path>& list) {
        std::vector<std::pair<std::string, std::string>> found;
        for (const fs::path& c : list) {
            std::string stem = chartStem(c);
            std::string diff = songPathName(pathStr(c.stem())) == key ? "Normal" : chartLabel(stem, key);
            if (toLower(diff).rfind("autochart ", 0) == 0) diff = "AutoChart " + diff.substr(10);  // saved by AutoChart (.ghac)
            for (auto& f : found)
                if (equalsI(f.first, diff)) diff += " (2)";
            found.push_back({diff, pathStr(c)});
            // A threadripper bundle (or ADR's .adr, .tbl): each of its charts a difficulty (x.thr#2...).
            if (thrBundleName(pathStr(c.filename())))
                if (const std::vector<std::string> parts = thrPartNames(pathStr(c)); parts.size() > 1)
                    for (size_t k = 1; k < parts.size(); ++k) {
                        std::string d2 = parts[k].empty() ? diff + " " + std::to_string(k + 1) : prettyName(parts[k]);
                        for (auto& f : found)
                            if (equalsI(f.first, d2)) d2 += " (" + std::to_string(k + 1) + ")";
                        found.push_back({d2, pathStr(c) + "#" + std::to_string(k + 1)});
                    }
        }
        std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
            const int oa = diffOrder(a.first), ob = diffOrder(b.first);
            return oa != ob ? oa < ob : a.first < b.first;
        });
        return found;
    };
    if (charts.empty()) {
        // No chart at all: offer AutoChart when the folder has audio.
        e.autoChart = true;
        e.subtitle = source + (kAutoChartOpen ? " - AutoChart" : " - no chart yet");
        e.diffs = {"Easy", "Normal", "Hard"};
        e.chartPaths = {"", "", ""};
    } else if (!vsliceChart.empty() && !meta.empty()) {
        std::string metaText;
        if (readTextFile(pathStr(meta), metaText)) {
            json::Document d;
            if (d.parse(metaText)) {
                const json::Value& m = d.root();
                std::string t(d.strOr(d.get(m, "songName"), ""));
                if (!t.empty()) e.title = t;
                if (const json::Value* pd = d.get(m, "playData"))
                    if (const json::Value* df = d.get(*pd, "difficulties"); df && df->type == json::Type::Array)
                        for (size_t i = 0; i < d.size(*df); ++i) {
                            e.diffs.push_back(prettyName(d.str(d.at(*df, i))));
                            e.chartPaths.push_back(pathStr(vsliceChart));
                        }
            }
        }
        if (e.diffs.empty()) { e.diffs = {"Normal"}; e.chartPaths = {pathStr(vsliceChart)}; }
        e.metaPath = pathStr(meta);
        // The song's charts of one difficulty beside it (issue #187): the
        // chart editor's <song>-hard.ghx (or .ghx.zst, .json...), one the
        // converter made. A difficulty the V-Slice chart has too plays that
        // file when it is the newer (or within 2 s of it: one chart a name);
        // one of another name is a difficulty more. (V-Slice's own charts,
        // <song>-chart-<variation>.json, are not these.)
        std::vector<fs::path> own;
        for (const fs::path& c : charts) {
            const std::string n = toLower(pathStr(c.filename()));
            if (c != vsliceChart && !(endsWithI(n, ".json") && n.find("-chart") != std::string::npos)) own.push_back(c);
        }
        fs::file_time_type vsAt{};
        vfs::writeTime(pathStr(vsliceChart), vsAt);
        const std::string vsPath = pathStr(vsliceChart);
        for (auto& f : labelled(own)) {
            fs::file_time_type at{};
            const fs::path* file = nullptr;
            for (const fs::path& c : own)
                if (f.second == pathStr(c) || f.second.rfind(pathStr(c) + "#", 0) == 0) file = &c;
            if (file) vfs::writeTime(pathStr(*file), at);
            size_t same = e.diffs.size();
            for (size_t i = 0; i < e.diffs.size(); ++i)
                if (equalsI(e.diffs[i], f.first) && e.chartPaths[i] == vsPath) same = i;
            if (same < e.diffs.size()) {
                if (vsAt - at <= std::chrono::seconds(2)) e.chartPaths[same] = f.second;
                continue;
            }
            const std::string name = f.first;
            for (int k = 2; std::any_of(e.diffs.begin(), e.diffs.end(), [&](const std::string& d) { return equalsI(d, f.first); }); ++k)
                f.first = name + " (" + std::to_string(k) + ")";
            e.diffs.push_back(f.first);
            e.chartPaths.push_back(f.second);
        }
    } else {
        // (V-Slice's metadata beside them, its chart gone: its name for the song.)
        if (!meta.empty()) {
            std::string t = metadataSongName(meta);
            if (!t.empty()) e.title = t;
        }
        for (auto& f : labelled(charts)) { e.diffs.push_back(f.first); e.chartPaths.push_back(f.second); }
    }

    if (!audioDirS.empty()) audioFilesInto(e, toPath(audioDirS));
    if (e.autoChart && e.inst.empty()) {
        // Any single audio file will do as the instrumental.
        for (const fs::path& f : listDir(toPath(audioDirS.empty() ? dirS : audioDirS), false))
            if (isAudioExt(toLower(pathStr(f.filename())))) { e.inst = pathStr(f); break; }
        if (e.inst.empty()) return;
    }
    songs.push_back(e);
}

// Codename Engine's song folder: songs/<song>/charts/ with a chart a
// difficulty (normal.json, hard.json...), the audio in songs/<song>/song/
// (Inst.ogg, Voices.ogg, Voices-<who>.ogg) and the song's tempo, name,
// colour and difficulties in songs/<song>/meta.json. Its charts folder, or
// none.
fs::path codenameCharts(const fs::path& songDir) {
    const fs::path c = childDirI(songDir, "charts");
    return !c.empty() && hasChartFile(c) ? c : fs::path();
}

void scanCodenameSong(std::vector<SongEntry>& songs, const fs::path& dir, const fs::path& charts,
                      const std::string& source, const std::string& modRoot) {
    const std::string folder = pathStr(dir.filename());
    SongEntry e;
    e.title = prettyName(folder);
    e.subtitle = source;
    e.id = "custom:" + source + "/" + songPathName(folder);
    e.color = colorFor(e.id);
    e.modRoot = modRoot;
    e.dataDir = pathStr(dir) + "/";
    e.songKey = folder;
    std::vector<std::string> order;  // meta.json's difficulties, in its order
    for (const fs::path& f : listDir(dir, false)) {
        if (!equalsI(pathStr(f.filename()), "meta.json")) continue;
        e.metaPath = pathStr(f);  // given to the chart's parser, as V-Slice's metadata is
        std::string text;
        json::Document d;
        if (!readTextFile(e.metaPath, text) || !d.parse(text) || d.root().type != json::Type::Object) break;
        const json::Value& m = d.root();
        const std::string t(d.strOr(d.get(m, "displayName"), d.strOr(d.get(m, "name"), "")));
        if (!t.empty()) e.title = t;
        if (const std::string_view c = d.strOr(d.get(m, "color"), ""); !c.empty())
            e.color = psych::parseColor(c, 0xFF000000u | e.color) & 0xFFFFFFu;
        if (const json::Value* df = d.get(m, "difficulties"); df && df->type == json::Type::Array)
            for (size_t i = 0; i < d.size(*df); ++i) order.push_back(toLower(d.str(d.at(*df, i))));
        break;
    }
    std::vector<std::pair<std::string, std::string>> found;
    for (const fs::path& c : chartsIn(charts)) {
        std::string diff = prettyName(chartStem(c));
        for (auto& f : found)
            if (equalsI(f.first, diff)) diff += " (2)";
        found.push_back({diff, pathStr(c)});
    }
    if (found.empty()) return;
    auto rank = [&](const std::string& d) {
        const auto it = std::find(order.begin(), order.end(), toLower(d));
        return size_t(it - order.begin());
    };
    std::stable_sort(found.begin(), found.end(), [&](const auto& a, const auto& b) {
        const size_t ra = rank(a.first), rb = rank(b.first);
        if (ra != rb) return ra < rb;
        const int oa = diffOrder(a.first), ob = diffOrder(b.first);
        return oa != ob ? oa < ob : a.first < b.first;
    });
    for (auto& f : found) {
        e.diffs.push_back(f.first);
        e.chartPaths.push_back(f.second);
    }
    const fs::path audio = childDirI(dir, "song");
    audioFilesInto(e, audio.empty() ? dir : audio);
    songs.push_back(e);
}

uint32_t le32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint32_t be32(const unsigned char* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]); }

}  // namespace

// ------------------------------------------------------------ audio length

double audioSeconds(const std::string& path) {
    vfs::Reader f;  // a mod's audio read inside its zip too (stored: where it is)
    if (!f.open(path)) return -1;
    const uint64_t size = f.size();
    std::vector<unsigned char> h(8192);
    h.resize(f.readAt(0, h.data(), h.size()));
    const size_t n = h.size();
    double secs = -1;
    if (n >= 12 && !std::memcmp(h.data(), "RIFF", 4) && !std::memcmp(h.data() + 8, "WAVE", 4)) {
        uint32_t byteRate = 0;
        for (size_t o = 12; o + 8 <= n;) {
            const uint32_t len = le32(&h[o + 4]);
            if (!std::memcmp(&h[o], "fmt ", 4) && o + 20 <= n) byteRate = le32(&h[o + 16]);
            if (!std::memcmp(&h[o], "data", 4)) {
                const uint64_t data = std::min<uint64_t>(len, size > o + 8 ? size - (o + 8) : 0);
                if (byteRate) secs = double(data) / byteRate;
                break;
            }
            o += 8 + size_t(len) + (len & 1);
        }
    } else if (n >= 4 && !std::memcmp(h.data(), "OggS", 4)) {
        uint32_t rate = 0;
        for (size_t o = 0; o + 16 <= n && !rate; ++o) {
            if (!std::memcmp(&h[o], "\x01vorbis", 7)) rate = le32(&h[o + 12]);
            else if (!std::memcmp(&h[o], "OpusHead", 8)) rate = 48000;  // Opus positions count 48 kHz samples
        }
        const uint64_t back = std::min<uint64_t>(size, 65536);
        std::vector<unsigned char> t(size_t(back), 0);
        if (rate && back >= 14) {
            t.resize(f.readAt(size - back, t.data(), t.size()));
            for (size_t o = t.size() >= 14 ? t.size() - 14 : 0; o-- > 0;) {
                if (std::memcmp(&t[o], "OggS", 4)) continue;
                const uint64_t g = uint64_t(le32(&t[o + 6])) | uint64_t(le32(&t[o + 10])) << 32;
                if (g != ~0ull) secs = double(g) / rate;
                break;
            }
        }
    } else if (n >= 26 && !std::memcmp(h.data(), "fLaC", 4)) {
        const unsigned char* s = &h[8];  // STREAMINFO follows its 4-byte block header
        const uint32_t rate = uint32_t(s[10]) << 12 | uint32_t(s[11]) << 4 | s[12] >> 4;
        const uint64_t total = uint64_t(s[13] & 0x0F) << 32 | uint64_t(be32(&s[14]));
        if (rate) secs = double(total) / rate;
    } else if (n >= 16 && !std::memcmp(h.data(), "qoaf", 4)) {
        const uint32_t samples = be32(&h[4]);
        const uint32_t rate = uint32_t(h[9]) << 16 | uint32_t(h[10]) << 8 | h[11];
        if (rate) secs = double(samples) / rate;
    } else {
        // MP3: the bitrate of the first frame (after any ID3v2 tag) over the file size.
        uint64_t tag = 0;
        if (n >= 10 && !std::memcmp(h.data(), "ID3", 3))
            tag = 10 + (uint64_t(h[6] & 0x7F) << 21 | uint64_t(h[7] & 0x7F) << 14 | uint64_t(h[8] & 0x7F) << 7 | (h[9] & 0x7F));
        std::vector<unsigned char> fr(4096);
        if (tag < size) {
            fr.resize(f.readAt(tag, fr.data(), fr.size()));
            static const int v1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
            static const int v2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
            for (size_t o = 0; o + 4 <= fr.size(); ++o) {
                if (fr[o] != 0xFF || (fr[o + 1] & 0xE0) != 0xE0) continue;
                const int version = (fr[o + 1] >> 3) & 3, layer = (fr[o + 1] >> 1) & 3, bi = fr[o + 2] >> 4;
                if (version == 1 || layer != 1 || bi == 0 || bi == 15) continue;  // Layer III frames only
                const int kbps = version == 3 ? v1[bi] : v2[bi];
                if (kbps) secs = double(size - tag - o) * 8.0 / (kbps * 1000.0);
                break;
            }
        }
    }
    return std::isfinite(secs) ? secs : -1;
}

// ------------------------------------------------------------- songs/ ----

// A song of loose audio (its AutoChart made from the sound): the charts
// AutoChart saved for it beside the audio ("<song>-autochart-<difficulty>.ghx",
// or .ghac, its format of before: one a name, the newest) join its
// difficulties.
void addSavedAutoCharts(SongEntry& e) {
    if (e.dataDir.empty() || e.songKey.empty()) return;
    const std::string prefix = toLower(e.songKey) + "-autochart-";
    std::vector<std::pair<std::string, std::string>> found;
    std::vector<fs::path> saved;
    for (const fs::path& f : listDir(toPath(e.dataDir), false)) {
        const std::string n = toLower(pathStr(f.filename()));
        if (n.rfind(prefix, 0) != 0) continue;
        // A GHX's name alone does not make it AutoChart's: its chart says so.
        if ((endsWithI(n, kGhxExt) && isResidentGhxAutoChart(pathStr(f))) ||
            (endsWithI(n, kAutoChartExt) && isLegacyOwnChart(pathStr(f))))
            saved.push_back(f);
    }
    keepOneChartAName(saved);
    for (const fs::path& f : saved) {
        const std::string stem = pathStr(f.stem());
        found.push_back({"AutoChart " + prettyName(stem.substr(prefix.size())), pathStr(f)});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        const int oa = diffOrder(a.first.substr(10)), ob = diffOrder(b.first.substr(10));
        return oa != ob ? oa < ob : a.first < b.first;
    });
    for (auto& f : found) {
        e.diffs.push_back(f.first);
        e.chartPaths.push_back(f.second);
    }
}

void scanSongsDir(const std::string& songsDirS, SongScan& out) {
    const fs::path songsDir = toPath(songsDirS);
    // Loose audio files in songs/: playable through AutoChart.
    for (const fs::path& f : listDir(songsDir, false)) {
        const std::string n = pathStr(f.filename());
        if (!isAudioExt(toLower(n))) continue;
        SongEntry e;
        e.title = prettyName(pathStr(f.stem()));
        e.subtitle = kAutoChartOpen ? "songs - AutoChart" : "songs - no chart yet";
        e.id = "custom:songs/" + songPathName(pathStr(f.stem()));
        e.color = colorFor(e.id);
        e.inst = pathStr(f);
        e.dataDir = songsDirS + (songsDirS.empty() || songsDirS.back() == '/' ? "" : "/");
        e.songKey = pathStr(f.stem());
        e.autoChart = true;
        e.diffs = {"Easy", "Normal", "Hard"};
        e.chartPaths = {"", "", ""};
        addSavedAutoCharts(e);
        out.songs.push_back(e);
    }
    const size_t loose = out.songs.size();
    for (const fs::path& d : listDir(songsDir, true)) scanSongFolder(out.songs, pathStr(d), pathStr(d), "songs", pathStr(d) + "/");
    // A loose file and a song folder of the same name (the one SNIFF's and
    // the chart editor's SAVE make for its charts, its audio with them): the
    // folder's song keeps the id, the loose file's AutoChart is "~auto" (as a
    // mod's AutoChart songs are), so each opens as itself.
    std::set<std::string> folders;
    for (size_t i = loose; i < out.songs.size(); ++i) folders.insert(out.songs[i].id);
    for (size_t i = 0; i < loose; ++i)
        if (folders.count(out.songs[i].id)) out.songs[i].id += "~auto";
}

bool keepSongAudio(const std::string& audioS, const std::string& dirS) {
    std::error_code ec;
    const fs::path audio = toPath(audioS), dir = toPath(dirS);
    const std::string stem = toLower(pathStr(audio.stem()));
    // Where it is, by a name a charted song's audio is found by.
    if (fs::equivalent(audio.parent_path(), dir, ec) && (stem.rfind("inst", 0) == 0 || stem.rfind("voices", 0) == 0)) return true;
    const fs::path dst = dir / toPath("Inst" + pathStr(audio.extension()));
    if (vfs::exists(pathStr(dst))) return true;
    if (vfs::inZip(audioS)) {  // a mod read inside its zip: the audio out of it, into the folder (the player's part of it)
        std::string data;
        if (!vfs::read(audioS, data)) return false;
        fs::create_directories(dir, ec);
        std::ofstream o(dst, std::ios::binary);
        return o.write(data.data(), std::streamsize(data.size())) && o.flush();
    }
    ec.clear();
    fs::create_hard_link(audio, dst, ec);  // the same file under the name: no second copy
    if (!ec) return true;
    ec.clear();
    return fs::copy_file(audio, dst, ec) && !ec;
}

// --------------------------------------------------------------- mods ----

void scanModsDir(const std::string& modsDirS, SongScan& out) {
    const fs::path modsDir = toPath(modsDirS);
    // Psych's load order, which the Mods menu sets: modsList.txt's (its "|0"
    // mods left out), then the folders it does not name yet, by name.
    std::map<std::string, size_t> rank;
    std::set<std::string> disabled;
    std::string listText;
    if (readTextFile(pathStr(modsDir / "modsList.txt"), listText))
        for (const modslist::Entry& e : modslist::parseList(listText)) {
            const std::string key = toLower(e.folder);
            if (rank.count(key)) continue;
            const size_t at = rank.size();
            rank[key] = at;
            if (!e.on) disabled.insert(key);
        }
    std::vector<fs::path> modDirs = listDir(modsDir, true);
    std::stable_sort(modDirs.begin(), modDirs.end(), [&](const fs::path& a, const fs::path& b) {
        auto at = [&](const fs::path& p) {
            const auto it = rank.find(toLower(pathStr(p.filename())));
            return it == rank.end() ? rank.size() : it->second;
        };
        return at(a) < at(b);
    });
    struct ModScan {
        fs::path dir;
        std::string folder, display;
        std::vector<Root> roots;
        std::vector<LooseDir> loose;
    };
    std::vector<ModScan> mods;
    for (size_t di = 0; di < modDirs.size(); ++di) {
        const fs::path& mod = modDirs[di];
        ModScan m;
        m.dir = mod;
        m.folder = pathStr(mod.filename());
        if (m.folder.empty() || m.folder[0] == '.' || disabled.count(toLower(m.folder))) continue;
        if (out.progress) out.progress(m.folder, 0.25 * double(di) / double(modDirs.size()));
        m.display = modDisplayName(mod);
        std::vector<std::pair<fs::path, int>> top;
        findRoots(mod, 0, top, m.loose);
        for (const auto& r : top) m.roots.push_back({r.first, {}});
        // Then what those roots hold besides data/ and songs/. They come after
        // the roots found first, so the ids of the songs found there stay put.
        for (const auto& r : top) findInner(r.first, r.second, m.roots, m.loose);
        // Charts kept straight in data/ rather than in data/<song>/.
        for (size_t i = 0; i < m.roots.size(); ++i)
            if (const fs::path data = childDirI(m.roots[i].dir, "data"); !data.empty()) m.loose.push_back({data, m.roots[i].dir});
        std::vector<std::string>& packRoots = out.packRoots[m.folder];
        collectAssetRoots(mod, 0, packRoots);
        out.sharedRoots.insert(out.sharedRoots.end(), packRoots.begin(), packRoots.end());
        mods.push_back(std::move(m));
    }

    // Audio folders of every mod, by fuzzy song name (for charts without audio).
    std::map<std::string, std::vector<std::pair<size_t, fs::path>>> audioIndex;
    for (size_t mi = 0; mi < mods.size(); ++mi)
        for (const Root& r : mods[mi].roots)
            for (const fs::path& s : listDir(childDirI(r.dir, "songs"), true))
                if (hasAudio(s)) audioIndex[fuzzyKey(pathStr(s.filename()))].push_back({mi, s});
    auto indexedAudio = [&](const std::string& key, size_t mi, AudioSet& a) {
        auto it = audioIndex.find(key);
        if (it == audioIndex.end()) return;
        const fs::path* best = &it->second.front().second;
        for (auto& c : it->second)
            if (c.first == mi) { best = &c.second; break; }
        a = audioIn(*best);
    };

    std::vector<SongEntry>& songs = out.songs;
    // Ids are unique: two song folders with the same name (data/x and
    // data/charts/x) keep apart.
    std::set<std::string> taken;
    for (const SongEntry& e : songs) taken.insert(e.id);
    auto claim = [&](std::string id) {
        if (taken.count(id))
            for (int n = 2;; ++n)
                if (!taken.count(id + "~" + std::to_string(n))) {
                    id += "~" + std::to_string(n);
                    break;
                }
        taken.insert(id);
        return id;
    };
    for (size_t mi = 0; mi < mods.size(); ++mi) {
        const ModScan& m = mods[mi];
        if (out.progress) out.progress(m.folder, 0.25 + 0.75 * double(mi) / double(mods.size()));
        const std::string source = m.display;
        const size_t modStart = songs.size();
        // Telling identical chart files apart: by size, and only when two
        // sizes match by the start and end of the files (read once).
        std::map<std::string, std::string> signatureOf;
        auto sameFile = [&](const std::string& a, const std::string& b) {
            if (a == b) return true;
            std::string fa, fb;
            int pa = 0, pb = 0;
            if (flpChartPath(a, fa, pa) || flpChartPath(b, fb, pb)) return false;  // FL Studio patterns: by name only
            if (fileSize(a) != fileSize(b)) return false;
            for (const std::string* p : {&a, &b})
                if (!signatureOf.count(*p)) signatureOf[*p] = fileSignature(toPath(*p));
            return signatureOf[a] == signatureOf[b];
        };
        // ---- content roots (Psych mods, full game builds)
        std::set<std::string> charted;  // fuzzy keys with charts in this mod
        std::vector<std::pair<std::string, fs::path>> audioOnly;
        for (size_t ri = 0; ri < m.roots.size(); ++ri) {
            const fs::path& root = m.roots[ri].dir;
            std::vector<std::string> assetRoots = assetRootsOf(root);
            if (!m.roots[ri].outer.empty()) appendUnique(assetRoots, assetRootsOf(m.roots[ri].outer));
            const fs::path data = childDirI(root, "data");
            const fs::path songsDir = childDirI(root, "songs");
            auto audioFor = [&](const std::string& name) -> fs::path {
                for (const fs::path& s : listDir(songsDir, true))
                    if (fuzzyKey(pathStr(s.filename())) == fuzzyKey(name)) return s;
                return {};
            };
            std::set<std::string> done;
            const size_t before = songs.size();
            auto songFolder = [&](const fs::path& s) {
                const std::string name = pathStr(s.filename());
                const fs::path audio = audioFor(name);
                const size_t n0 = songs.size();
                scanSongFolder(songs, pathStr(s), pathStr(audio), source, pathStr(root) + "/");
                // Charts kept in songs/<song>/ too: offered as extra difficulties,
                // in any of the game's formats (a .ghx or .ghx.zst left alone
                // there, its JSON gone: issue #187), one a name.
                if (!audio.empty() && hasChartFile(audio) && songs.size() > n0 && songs.back().songKey == name) {
                    SongEntry& e = songs.back();
                    for (const fs::path& f : chartsIn(audio)) {
                        std::string label = chartLabel(chartStem(f), songPathName(name));
                        for (const std::string& d : e.diffs)
                            if (equalsI(d, label)) label += " (songs)";
                        e.diffs.push_back(label);
                        e.chartPaths.push_back(pathStr(f));
                    }
                }
                done.insert(fuzzyKey(name));
            };
            for (const fs::path& s : listDir(data, true)) {
                const std::string name = pathStr(s.filename());
                if (equalsI(name, "songs")) {  // V-Slice layout: data/songs/<song>/
                    for (const fs::path& s2 : listDir(s, true)) {
                        const std::string n2 = pathStr(s2.filename());
                        scanSongFolder(songs, pathStr(s2), pathStr(audioFor(n2)), source, pathStr(root) + "/");
                        done.insert(fuzzyKey(n2));
                    }
                    continue;
                }
                if (notSongFolder(name)) continue;
                if (hasChartFile(s)) {
                    songFolder(s);
                    continue;
                }
                // A folder of song folders: data/charts/<song>/.
                for (const fs::path& s2 : listDir(s, true))
                    if (!notSongFolder(pathStr(s2.filename())) && hasChartFile(s2)) songFolder(s2);
            }
            for (const fs::path& s : listDir(songsDir, true)) {
                const std::string name = pathStr(s.filename());
                if (done.count(fuzzyKey(name))) continue;
                if (const fs::path cn = codenameCharts(s); !cn.empty()) {  // Codename Engine's songs/<song>/charts/
                    scanCodenameSong(songs, s, cn, source, pathStr(root) + "/");
                    done.insert(fuzzyKey(name));
                } else if (hasChartFile(s)) {
                    scanSongFolder(songs, pathStr(s), pathStr(s), source, pathStr(root) + "/");
                    done.insert(fuzzyKey(name));
                } else if (hasAudio(s)) {
                    audioOnly.push_back({name, s});
                }
            }
            for (size_t i = before; i < songs.size(); ++i) {
                SongEntry& e = songs[i];
                e.assetRoots = assetRoots;
                e.pack = m.folder;
                // Ids follow the folder (display names can repeat between mods).
                std::string id = "custom:" + m.folder + "/" + songPathName(e.songKey) + (e.autoChart ? "~auto" : "");
                if (ri > 0) id += "~" + std::to_string(ri);
                e.id = claim(id);
                if (!e.autoChart) charted.insert(fuzzyKey(e.songKey));
                if (!e.autoChart && e.inst.empty()) {
                    // No audio in this build: the same song from another folder or mod.
                    AudioSet a;
                    indexedAudio(fuzzyKey(e.songKey), mi, a);
                    e.inst = a.inst;
                    e.voices = a.voices;
                    e.voicesP = a.voicesP;
                    e.voicesO = a.voicesO;
                    e.diffAudio = a.per;
                    if (e.inst.empty()) {
                        e.noAudio = true;
                        e.subtitle += " - no audio";
                    }
                }
            }
        }

        // ---- loose charts anywhere else in the mod
        struct Group {
            std::string title, key;
            fs::path dir, root;
            std::vector<std::pair<std::string, std::string>> charts;  // label, path
        };
        std::vector<Group> groups;
        auto groupFor = [&](const std::string& title, const std::string& key, const LooseDir& ld) -> Group& {
            for (Group& x : groups)
                if (x.key == key) return x;
            groups.push_back({title, key, ld.dir, ld.root, {}});
            return groups.back();
        };
        for (const LooseDir& ld : m.loose) {
            // FL Studio projects charted for SNIFF: each pattern with notes in
            // the chart lanes is a difficulty ("song.flp#3").
            for (const fs::path& f : listDir(ld.dir, false)) {
                const std::string n = toLower(pathStr(f.filename()));
                if (!endsWithI(n, ".flp") && !endsWithI(n, ".fsc")) continue;
                if (fileSize(pathStr(f)) > (256u << 20)) continue;
                FlpProject proj;
                std::string err;
                if (!readFlpFile(pathStr(f), proj, err)) continue;
                const std::vector<int> pats = flpChartPatterns(proj);
                if (pats.empty()) continue;  // a music project, not a chart
                std::string title = proj.title.empty() ? prettyName(stripVariant(pathStr(f.stem()))) : proj.title;
                std::string key = fuzzyKey(title);
                if (key.empty()) key = groupKey(title);
                Group& g = groupFor(title, key, ld);
                for (int pat : pats) {
                    std::string label = (pats.size() == 1 ? std::string("Normal") : flpPatternLabel(proj, pat)) + " (FL Studio)";
                    for (int k = 2; std::any_of(g.charts.begin(), g.charts.end(), [&](const auto& c) { return equalsI(c.first, label); }); ++k)
                        label = (pats.size() == 1 ? std::string("Normal") : flpPatternLabel(proj, pat)) + " (FL Studio " +
                                std::to_string(k) + ")";
                    g.charts.push_back({label, pathStr(f) + "#" + std::to_string(pat)});
                }
            }
            for (const fs::path& f : chartsIn(ld.dir)) {
                ChartPeek pk;
                if (!looksLikeChart(f, pk)) pk = peekChart(pathStr(f));  // a .ghx (issue #187): its song's name in it
                std::string stem = chartStem(f);
                // PulseForge editor files: <name>.pfchart.json, <name>.autosave.pfchart.json
                const char* editorFile = nullptr;
                if (endsWithI(stem, ".pfchart")) {
                    stem.resize(stem.size() - 8);
                    editorFile = " (project)";
                }
                if (endsWithI(stem, ".autosave")) {
                    stem.resize(stem.size() - 9);
                    editorFile = " (autosave)";
                }
                std::string title = trim(pk.song);
                std::string key = fuzzyKey(title);
                if (key.empty()) {
                    title = prettyName(stripVariant(stem));
                    key = fuzzyKey(title);
                }
                if (key.empty()) key = groupKey(title.empty() ? stem : title);
                Group* g = nullptr;
                for (Group& x : groups)
                    if (x.key == key) g = &x;
                if (!g) {
                    groups.push_back({title.empty() ? prettyName(stem) : title, key, ld.dir, ld.root, {}});
                    g = &groups.back();
                }
                bool copy = false;  // the same chart in two folders
                for (const auto& c : g->charts) copy = copy || sameFile(c.second, pathStr(f));
                if (copy) continue;
                // Label: the file name without the song name.
                std::string label = stem;
                const std::string sk = fuzzyKey(stem);
                if (sk.rfind(key, 0) == 0) {
                    size_t cut = 0, matched = 0;
                    while (cut < stem.size() && matched < key.size()) {
                        if (std::isalnum((unsigned char)stem[cut])) ++matched;
                        ++cut;
                    }
                    label = stem.substr(cut);
                    while (!label.empty() && !std::isalnum((unsigned char)label[0])) label.erase(0, 1);
                }
                if (pk.pulseForge && !pk.difficulty.empty() && sk.rfind(key, 0) != 0) label = pk.difficulty;
                label = label.empty() ? (pk.difficulty.empty() ? "Normal" : prettyName(pk.difficulty)) : prettyName(label);
                if (editorFile) label += editorFile;
                auto labelTaken = [&](const std::string& l) {
                    for (auto& c : g->charts)
                        if (equalsI(c.first, l)) return true;
                    return false;
                };
                if (labelTaken(label))
                    for (int n = 2;; ++n)
                        if (!labelTaken(label + " (" + std::to_string(n) + ")")) {
                            label += " (" + std::to_string(n) + ")";
                            break;
                        }
                g->charts.push_back({label, pathStr(f)});
            }
        }
        for (Group& g : groups) {
            std::stable_sort(g.charts.begin(), g.charts.end(), [](const auto& a, const auto& b) {
                const int oa = diffOrder(a.first.substr(0, a.first.find(' '))), ob = diffOrder(b.first.substr(0, b.first.find(' ')));
                return oa != ob ? oa < ob : a.first < b.first;
            });
            SongEntry e;
            e.title = g.title;
            e.subtitle = source;
            std::string id = "custom:" + m.folder + "/" + songPathName(g.title);
            if (taken.count(id)) id += "~" + fuzzyKey(pathStr(g.dir.filename()));
            e.id = claim(id);
            e.color = colorFor(e.id);
            e.modRoot = pathStr(g.root.empty() ? g.dir : g.root) + "/";
            e.dataDir = pathStr(g.dir) + "/";
            e.songKey = songPathName(g.title);
            e.assetRoots = {pathStr(g.dir) + "/"};
            if (!g.root.empty()) appendUnique(e.assetRoots, assetRootsOf(g.root));
            e.pack = m.folder;
            for (auto& c : g.charts) { e.diffs.push_back(c.first); e.chartPaths.push_back(c.second); }
            // Audio: next to the charts, else any mod's songs/<song>/ (this mod first).
            AudioSet a;
            size_t groupsInDir = 0;
            for (const Group& o : groups) groupsInDir += o.dir == g.dir;
            {
                AudioSet here = audioIn(g.dir, g.key);
                const bool named = !here.inst.empty() && fuzzyKey(toPath(here.inst).stem().string()).find(g.key) != std::string::npos;
                const bool instName = !here.inst.empty() && toLower(pathStr(toPath(here.inst).stem())).rfind("inst", 0) == 0;
                if (named || (instName && groupsInDir == 1)) a = here;
            }
            if (a.inst.empty()) indexedAudio(g.key, mi, a);
            e.inst = a.inst;
            e.voices = a.voices;
            e.voicesP = a.voicesP;
            e.voicesO = a.voicesO;
            e.diffAudio = a.per;
            if (e.inst.empty()) {
                e.noAudio = true;
                e.subtitle += " - no audio";
            }
            charted.insert(g.key);
            songs.push_back(e);
        }

        // ---- copies: a song whose charts are all in another entry of the same
        // song (a game build next to its source, a chart copied to two
        // folders) is offered once, by the entry that has them all.
        {
            const size_t n = songs.size() - modStart;
            std::vector<std::vector<std::string>> files(n);  // each entry's chart files, once each
            std::map<std::string, std::vector<size_t>> bySong;
            for (size_t i = 0; i < n; ++i) {
                const SongEntry& e = songs[modStart + i];
                if (e.autoChart) continue;
                for (const std::string& p : e.chartPaths)
                    if (!p.empty() && std::find(files[i].begin(), files[i].end(), p) == files[i].end()) files[i].push_back(p);
                if (!files[i].empty()) bySong[groupKey(e.songKey)].push_back(i);
            }
            // Every chart of a has an identical file among b's.
            auto inside = [&](size_t a, size_t b) {
                for (const std::string& pa : files[a]) {
                    bool found = false;
                    for (const std::string& pb : files[b]) found = found || sameFile(pa, pb);
                    if (!found) return false;
                }
                return true;
            };
            std::vector<bool> drop(n, false);
            for (auto& [key, list] : bySong) {
                if (list.size() < 2) continue;
                for (size_t a : list)
                    for (size_t b : list) {
                        if (a == b || drop[b] || files[a].size() > files[b].size()) continue;
                        if ((files[a].size() < files[b].size() || a > b) && inside(a, b)) {
                            drop[a] = true;
                            break;
                        }
                    }
            }
            for (size_t i = n; i-- > 0;)
                if (drop[i]) songs.erase(songs.begin() + std::ptrdiff_t(modStart + i));
        }

        // ---- audio without a chart anywhere in the mod: AutoChart
        for (auto& [name, dir] : audioOnly) {
            if (charted.count(fuzzyKey(name))) continue;
            scanSongFolder(songs, pathStr(dir), pathStr(dir), source, pathStr(dir.parent_path().parent_path()) + "/");
            if (!songs.empty() && songs.back().songKey == name) {
                SongEntry& e = songs.back();
                e.assetRoots = assetRootsOf(dir.parent_path().parent_path());
                e.pack = m.folder;
                e.id = claim("custom:" + m.folder + "/" + songPathName(name) + "~auto");
            }
            charted.insert(fuzzyKey(name));
        }

        // ---- loose audio files that no song uses (a pack of songs without
        // charts): AutoChart. Shorter than 30 s is a sound effect, not a song.
        std::set<std::string> used;
        for (size_t i = modStart; i < songs.size(); ++i)
            for (const std::string* p : {&songs[i].inst, &songs[i].voices, &songs[i].voicesP, &songs[i].voicesO})
                if (!p->empty()) used.insert(*p);
        for (const LooseDir& ld : m.loose) {
            struct Track { std::string base, key, inst, mix, voices; };
            std::vector<Track> tracks;
            for (const fs::path& f : listDir(ld.dir, false)) {
                if (!isAudioExt(toLower(pathStr(f.filename())))) continue;
                const std::string p = pathStr(f);
                if (used.count(p)) continue;
                int role = 0;
                std::string base = audioBase(pathStr(f.stem()), role);
                if (genericAudioName(base)) base = pathStr(ld.dir.filename());
                const std::string key = groupKey(base);
                Track* t = nullptr;
                for (Track& x : tracks)
                    if (x.key == key) t = &x;
                if (!t) {
                    tracks.push_back({base, key, {}, {}, {}});
                    t = &tracks.back();
                }
                std::string& slot = role == 1 ? t->inst : role == 2 ? t->voices : t->mix;
                if (slot.empty()) slot = p;
            }
            for (const Track& t : tracks) {
                const std::string inst = !t.inst.empty() ? t.inst : t.mix;
                if (inst.empty()) continue;  // vocals alone
                const std::string fk = fuzzyKey(t.base);
                if (!fk.empty() && charted.count(fk)) continue;
                const double secs = audioSeconds(inst);
                if (secs >= 0 ? secs < 30 : fileSize(inst) < 400000) continue;
                SongEntry e;
                e.title = prettyName(t.base);
                e.subtitle = source + (kAutoChartOpen ? " - AutoChart" : " - no chart yet");
                e.id = claim("custom:" + m.folder + "/" + songPathName(e.title) + "~auto");
                e.color = colorFor(e.id);
                e.modRoot = pathStr(ld.root.empty() ? ld.dir : ld.root) + "/";
                e.dataDir = pathStr(ld.dir) + "/";
                e.songKey = songPathName(e.title);
                e.assetRoots = {pathStr(ld.dir) + "/"};
                if (!ld.root.empty()) appendUnique(e.assetRoots, assetRootsOf(ld.root));
                e.pack = m.folder;
                e.inst = inst;
                e.voices = t.voices;  // "Song.ogg" next to "Song (Vocals).ogg" is the instrumental
                e.autoChart = true;
                e.diffs = {"Easy", "Normal", "Hard"};
                e.chartPaths = {"", "", ""};
                addSavedAutoCharts(e);
                if (!fk.empty()) charted.insert(fk);
                songs.push_back(e);
            }
        }

        // The same song twice in a mod (a source tree and its build, two
        // versions): the subtitle says which folder each one comes from.
        std::map<std::string, int> titles;
        for (size_t i = modStart; i < songs.size(); ++i) ++titles[toLower(songs[i].title)];
        for (size_t i = modStart; i < songs.size(); ++i) {
            SongEntry& e = songs[i];
            if (titles[toLower(e.title)] < 2) continue;
            const fs::path rel = toPath(e.modRoot).lexically_relative(m.dir);
            std::string where = rel.empty() ? std::string() : pathStr(rel);
            while (!where.empty() && (where.back() == '/' || where.back() == '.')) where.pop_back();
            if (!where.empty()) e.subtitle += " - " + where;
        }
    }

    // Merge add-on difficulties (e.g. abode-explicit) into the main song entry
    // when they share the same songKey and have no separate audio of their own.
    std::vector<bool> merged(songs.size(), false);
    for (size_t i = 0; i < songs.size(); ++i) {
        if (merged[i] || songs[i].autoChart || songs[i].songKey.empty() || songs[i].inst.empty()) continue;
        SongEntry& a = songs[i];
        for (size_t j = 0; j < songs.size(); ++j) {
            if (i == j || merged[j] || songs[j].autoChart || (songs[j].songKey != a.songKey && fuzzyKey(songs[j].title) != fuzzyKey(a.title))) continue;
            const SongEntry& b = songs[j];
            if (!b.inst.empty() && b.inst != a.inst) continue;
            for (size_t k = 0; k < b.diffs.size() && k < b.chartPaths.size(); ++k) {
                bool dup = false;
                for (const std::string& d : a.diffs)
                    if (equalsI(d, b.diffs[k])) { dup = true; break; }
                if (!dup) {
                    a.diffs.push_back(b.diffs[k]);
                    a.chartPaths.push_back(b.chartPaths[k]);
                }
            }
            merged[j] = true;
        }
    }
    if (std::any_of(merged.begin(), merged.end(), [](bool m) { return m; })) {
        std::vector<SongEntry> kept;
        kept.reserve(songs.size());
        for (size_t i = 0; i < songs.size(); ++i)
            if (!merged[i]) kept.push_back(std::move(songs[i]));
        songs.swap(kept);
    }
}

std::vector<std::string> sharedRootsFor(const SongScan& scan, const SongEntry& e) {
    std::vector<std::string> out;
    if (auto it = scan.packRoots.find(e.pack); it != scan.packRoots.end()) out = it->second;
    out.insert(out.end(), scan.sharedRoots.begin(), scan.sharedRoots.end());
    return out;  // Files::setSharedRoots drops repeats and the song's own roots
}

std::string findSongIcon(const SongEntry& e, const std::vector<std::string>& sharedRoots) {
    if (e.builtin || e.autoChart) return "";
    std::string character;
    for (const std::string& path : e.chartPaths) {  // the first chart that names one
        character = peekChart(path).player2;
        if (!character.empty()) break;
    }
    if (character.empty()) return "";
    return findCharacterIcon(e, sharedRoots, character);
}

std::string findCharacterIcon(const SongEntry& e, const std::vector<std::string>& sharedRoots, const std::string& character) {
    if (character.empty()) return "";
    scene::Files files;
    files.setRoots(e.assetRoots);
    files.setSharedRoots(sharedRoots);
    // The character's "healthicon"; its own name when it has none.
    std::string icon = character, text;
    const std::string cj = files.find("characters/" + character + ".json");
    const char* builtin = cj.empty() ? basegame::characterJson(character) : nullptr;
    if (!cj.empty()) scene::readFile(cj, text);
    else if (builtin) text = builtin;
    if (!text.empty()) {
        json::Document doc;
        if (doc.parse(text)) {
            const std::string_view hi = doc.strOr(doc.get(doc.root(), "healthicon"), "");
            if (!hi.empty()) icon = std::string(hi);
        }
    }
    for (const std::string& rel : {"images/icons/icon-" + icon + ".png", "images/icons/" + icon + ".png"}) {
        const std::string f = files.find(rel);
        if (!f.empty()) return f;
    }
    return "";
}

}  // namespace gh
