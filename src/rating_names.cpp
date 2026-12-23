// Rating names (rating_names.hpp): the game's own lists, and the mods'
// data/ratingQuotes/ read as Threadripper Lite lays them out.
#include "rating_names.hpp"

#include <algorithm>
#include <cstdlib>

#include "common.hpp"
#include "vfs.hpp"

namespace gh {

const std::string& RatingList::at(double acc) const {
    static const std::string none = "?";
    if (tiers.empty()) return none;
    if (acc < 1.0)
        for (size_t i = 0; i + 1 < tiers.size(); ++i)
            if (acc < tiers[i].second) return tiers[i].first;
    return tiers.back().first;
}

bool parseRatingList(const std::string& text, RatingList& out) {
    out.tiers.clear();
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(std::string_view(text).substr(at, end - at));
        at = end + 1;
        if (out.tiers.empty() && line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
            (unsigned char)line[2] == 0xBF)
            line = trim(std::string_view(line).substr(3));  // a byte order mark
        const size_t comma = line.rfind(',');
        if (line.empty() || comma == std::string::npos) continue;
        const std::string name = trim(std::string_view(line).substr(0, comma));
        const std::string num = trim(std::string_view(line).substr(comma + 1));
        char* stop = nullptr;
        const double v = std::strtod(num.c_str(), &stop);
        if (name.empty() || num.empty() || !stop || *stop != '\0' || !(v >= 0.0) || v > 1e9) continue;
        out.tiers.emplace_back(name, v);
    }
    // A list in percents (90 rather than 0.9).
    double top = 0;
    for (const auto& t : out.tiers) top = std::max(top, t.second);
    if (top > 1.0 + 1e-9)
        for (auto& t : out.tiers) t.second /= 100.0;
    return !out.tiers.empty();
}

const std::vector<std::pair<std::string, RatingList>>& builtinRatingLists() {
    static const std::vector<std::pair<std::string, RatingList>> lists = [] {
        auto make = [](std::initializer_list<std::pair<const char*, double>> l) {
            RatingList r;
            for (const auto& [n, v] : l) r.tiers.emplace_back(n, v);
            return r;
        };
        std::vector<std::pair<std::string, RatingList>> v;
        v.emplace_back("Letters", make({{"F", 0.5}, {"E", 0.6}, {"D", 0.7}, {"C", 0.8}, {"B", 0.85}, {"B+", 0.9}, {"A", 0.93},
                                        {"A+", 0.96}, {"S", 0.98}, {"S+", 0.995}, {"SS", 1.0}, {"SSS", 1.0}}));
        v.emplace_back("Words", make({{"Lost", 0.2}, {"Struggling", 0.4}, {"Shaky", 0.5}, {"Wobbly", 0.6}, {"Okay", 0.7},
                                      {"Decent", 0.8}, {"Solid", 0.85}, {"Sharp", 0.9}, {"Excellent", 0.95}, {"Brilliant", 0.99},
                                      {"Nearly flawless", 1.0}, {"Flawless", 1.0}}));
        v.emplace_back("Forge", make({{"Scrap", 0.2}, {"Slag", 0.4}, {"Raw ore", 0.5}, {"Molten", 0.6}, {"Cast", 0.7},
                                      {"Hammered", 0.8}, {"Tempered", 0.9}, {"Polished", 0.95}, {"Forged", 0.99},
                                      {"Masterwork", 1.0}, {"Pulseforged!", 1.0}}));
        return v;
    }();
    return lists;
}

namespace {

std::string join(const std::string& dir, const std::string& name) {
    if (dir.empty() || dir.back() == '/' || dir.back() == '\\') return dir + name;
    return dir + '/' + name;
}

// The entry of `dir` named `name` in any letter case ("" when none).
std::string childI(const std::string& dir, std::string_view name, bool wantDir) {
    for (const vfs::Entry& e : vfs::list(dir))
        if (e.dir == wantDir && equalsI(e.name, name)) return join(dir, e.name);
    return {};
}

}  // namespace

std::vector<RatingListFile> findRatingLists(const std::vector<std::string>& roots) {
    std::vector<RatingListFile> out;
    std::vector<std::string> seen;
    for (const std::string& root : roots) {
        if (root.empty() || std::find(seen.begin(), seen.end(), root) != seen.end()) continue;
        seen.push_back(root);
        const std::string data = childI(root, "data", true);
        const std::string dir = data.empty() ? std::string() : childI(data, "ratingQuotes", true);
        const std::string listFile = dir.empty() ? std::string() : childI(dir, "list.txt", false);
        std::string text;
        if (listFile.empty() || !vfs::read(listFile, text, uint64_t(1) << 20)) continue;
        size_t at = 0;
        while (at <= text.size()) {
            size_t end = text.find('\n', at);
            if (end == std::string::npos) end = text.size();
            std::string name = trim(std::string_view(text).substr(at, end - at));
            at = end + 1;
            if (name.size() >= 3 && (unsigned char)name[0] == 0xEF && (unsigned char)name[1] == 0xBB && (unsigned char)name[2] == 0xBF)
                name = trim(std::string_view(name).substr(3));
            if (name.empty()) continue;
            bool have = false;
            for (const RatingListFile& f : out) have = have || equalsI(f.name, name);
            for (const auto& b : builtinRatingLists()) have = have || equalsI(b.first, name);
            if (have || equalsI(name, "Auto") || equalsI(name, "Psych") || equalsI(name, "Ranks")) continue;
            const std::string file = childI(dir, name + ".txt", false);
            if (!file.empty()) out.push_back({name, file});
        }
    }
    return out;
}

std::string modDataFile(const std::string& modRoot, const std::string& name) {
    if (modRoot.empty()) return {};
    const std::string data = childI(modRoot, "data", true);
    return data.empty() ? std::string() : childI(data, name, false);
}

std::vector<std::string> readTextLines(const std::string& path, size_t maxLines, size_t maxLen) {
    std::vector<std::string> out;
    std::string text;
    if (path.empty() || !vfs::read(path, text, uint64_t(4) << 20)) return out;
    size_t at = 0;
    while (at <= text.size() && out.size() < maxLines) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(std::string_view(text).substr(at, end - at));
        at = end + 1;
        if (line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF)
            line = trim(std::string_view(line).substr(3));
        if (line.size() > maxLen) {
            size_t cut = maxLen;
            while (cut > 0 && ((unsigned char)line[cut] & 0xC0) == 0x80) --cut;  // not inside a letter
            line.resize(cut);
        }
        if (!line.empty()) out.push_back(std::move(line));
    }
    return out;
}

bool loadRatingList(const std::string& name, const std::vector<RatingListFile>& found, RatingList& out) {
    for (const auto& b : builtinRatingLists())
        if (equalsI(b.first, name)) {
            out = b.second;
            return true;
        }
    for (const RatingListFile& f : found)
        if (equalsI(f.name, name)) {
            std::string text;
            return vfs::read(f.path, text, uint64_t(1) << 20) && parseRatingList(text, out);
        }
    return false;
}

}  // namespace gh
