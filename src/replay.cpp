// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "replay.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "common.hpp"
#include "keys.hpp"

namespace gh {

namespace {
std::filesystem::path toPath(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
}

std::string replayFileName(const std::string& songId, const std::string& diff, const char* kind) {
    std::string n;
    for (char c : songId + "-" + diff) n += (std::isalnum((unsigned char)c) || c == '-') ? char(std::tolower((unsigned char)c)) : '_';
    return n + "-" + kind + ".ghr";
}

std::string runScoreId(const std::string& songId, const RunScoreTags& t) {
    std::string id = songId;
    if (t.opponent) id += "#opponent";
    if (t.autoChart) id += "#autochart";
    if (t.bothSides) id += "#bothsides";
    if (t.split) id += "#split";
    if (t.jacks > 0) id += "#jacks" + std::to_string(t.jacks);
    if (t.notesPerHit > 1) id += "#perhit" + std::to_string(t.notesPerHit);
    if (t.holdAutoHits > 0 && t.holdAutoOwn) id += "#holdauto" + std::to_string(t.holdAutoHits);
    if (t.cpu && t.cpuOwn) id += "#cpu";
    if (t.spam && t.spamOwn) id += "#spamall";
    return id;
}

bool Replay::save(const std::string& path) const {
    std::error_code ec;
    std::filesystem::create_directories(toPath(path).parent_path(), ec);
    std::ofstream f(toPath(path), std::ios::binary);
    if (!f) return false;
    f << "GHREPLAY 1\n";
    f << "song=" << songId << "\ndiff=" << diff << "\ntitle=" << title << "\ndate=" << date << "\n";
    f << "rate=" << rate << "\nmirror=" << mirror << "\nghost=" << ghostTapping << "\nkeys=" << keys << "\n";
    {
        char w[512];
        std::snprintf(w, sizeof w, "windows=%.4f,%.4f,%.4f,%.4f\nratingOffset=%.4f\n", windows[0], windows[1], windows[2], windows[3],
                      ratingOffset);
        f << w;
        std::snprintf(w, sizeof w, "ezspam=%d\ndrain=%d,%.4f\npractice=%d\n", ezSpam ? 1 : 0, opponentDrain ? 1 : 0, drainLevel,
                      practice ? 1 : 0);
        f << w;
        if (noMultipliers >= 0) f << "nomult=" << (noMultipliers ? 1 : 0) << "\n";
        if (wrCounts >= 0) f << "wrcounts=" << (wrCounts ? 1 : 0) << "\n";
        if (denpaBug) f << "denpa=1\n";
        std::snprintf(w, sizeof w, "health=%.4f,%.4f\ninstakill=%d\nbothsides=%d\njacks=%d\nperhit=%d\noverhealth=%d\nholdonehit=%d\n",
                      healthGain, healthLoss, instakill ? 1 : 0, bothSides ? 1 : 0, jacks, notesPerHit, overHealth, holdsOneHit ? 1 : 0);
        f << w;
        if (holdAutoHits) f << "holdauto=" << holdAutoHits << "\n";
        if (cpuSpread > 0) f << "cpuspread=" << cpuSpread << "\n";
    }
    f << "score=" << score << "\nacc=" << acc << "\nmisses=" << misses << "\nevents=" << events.size() << "\n";
    char buf[64];
    for (const ReplayEvent& e : events) {
        std::snprintf(buf, sizeof buf, "%.4f %d %d\n", e.t, int(e.lane), e.down ? 1 : 0);
        f << buf;
    }
    return bool(f);
}

bool Replay::load(const std::string& path) {
    std::ifstream f(toPath(path), std::ios::binary);
    if (!f) return false;
    std::string line;
    if (!std::getline(f, line) || line.rfind("GHREPLAY", 0) != 0) return false;
    *this = Replay();
    size_t count = 0;
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) break;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "song") songId = v;
        else if (k == "diff") diff = v;
        else if (k == "title") title = v;
        else if (k == "date") date = v;
        else if (k == "rate") rate = std::atof(v.c_str());
        else if (k == "mirror") mirror = v == "1";
        else if (k == "ghost") ghostTapping = v == "1";
        else if (k == "keys") keys = std::atoi(v.c_str());
        else if (k == "windows") std::sscanf(v.c_str(), "%lf,%lf,%lf,%lf", &windows[0], &windows[1], &windows[2], &windows[3]);
        else if (k == "ratingOffset") ratingOffset = std::atof(v.c_str());
        else if (k == "ezspam") ezSpam = v == "1";
        else if (k == "practice") practice = v == "1";
        else if (k == "nomult") noMultipliers = v == "1" ? 1 : 0;
        else if (k == "wrcounts") wrCounts = v == "1" ? 1 : 0;
        else if (k == "health") {
            if (std::sscanf(v.c_str(), "%lf,%lf", &healthGain, &healthLoss) != 2 || !(healthGain > 0) || !(healthLoss > 0))
                healthGain = healthLoss = 1.0;
        }
        else if (k == "instakill") instakill = v == "1";
        else if (k == "bothsides") bothSides = v == "1";
        else if (k == "jacks") jacks = clampv(std::atoi(v.c_str()), 0, 100);
        else if (k == "perhit") notesPerHit = clampv(std::atoi(v.c_str()), 1, 1000000000);
        else if (k == "overhealth") overHealth = clampv(std::atoi(v.c_str()), 0, 3);
        else if (k == "holdonehit") holdsOneHit = v == "1";
        else if (k == "holdauto") holdAutoHits = clampv(std::atoi(v.c_str()), 0, 3);
        else if (k == "cpuspread") cpuSpread = clampv(std::atof(v.c_str()), 0.0, 1000.0);
        else if (k == "denpa") denpaBug = v == "1";
        else if (k == "drain") {
            int on = 0;
            if (std::sscanf(v.c_str(), "%d,%lf", &on, &drainLevel) >= 1) opponentDrain = on != 0;
        }
        else if (k == "score") score = std::atoll(v.c_str());
        else if (k == "acc") acc = std::atof(v.c_str());
        else if (k == "misses") misses = std::atoll(v.c_str());
        else if (k == "events") { count = size_t(std::atoll(v.c_str())); break; }
    }
    events.reserve(count);
    double t;
    int lane, down;
    while (f >> t >> lane >> down)  // lanes were cut at 9 keys; kReplayCpu turns CPU control on or off
        events.push_back({t, lane == kReplayCpu ? kReplayCpu : uint16_t(clampv(lane, 0, kMaxKeys - 1)), down != 0});
    if (!(rate > 0)) rate = 1.0;
    return !songId.empty();
}

}  // namespace gh
