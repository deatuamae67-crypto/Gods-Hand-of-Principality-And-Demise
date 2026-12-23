// Rating names: the word the score line gives for how a song is going
// (Psych's "Sick!", the game's S+...), from lists - the game's own and the
// mods' data/ratingQuotes/ (Threadripper Lite's rating quotes: list.txt
// names the lists, one a line; each <name>.txt has a "Name, 0.9" line per
// rating, shown below that accuracy, the last one at 100%).
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace gh {

struct RatingList {
    std::vector<std::pair<std::string, double>> tiers;  // a name, shown below this accuracy (0..1)
    bool empty() const { return tiers.empty(); }
    // The name for an accuracy (0..1): the first one it is below, as Psych
    // reads its list (the last name's own number is not looked at); 100%,
    // or past every number, the last.
    const std::string& at(double acc) const;
};

// "Name, 0.9" lines: the number after the last comma (a name may have commas
// in it), an accuracy from 0 to 1 (a list written in percents - a number
// past 1 - is read as percents). False when no line is a rating.
bool parseRatingList(const std::string& text, RatingList& out);

// The game's own lists (Options > Rating names), after Auto, Psych and
// Ranks, which are worked out as they always were.
const std::vector<std::pair<std::string, RatingList>>& builtinRatingLists();

struct RatingListFile {
    std::string name, path;
};
// The lists in these folders' data/ratingQuotes/ (mods' folders, a Psych
// copy's assets/), as their list.txt names them, in its order, each name
// once (where it is found first). Mods read inside their zips too.
std::vector<RatingListFile> findRatingLists(const std::vector<std::string>& roots);

// A file of a mod's data/ folder (data/windowTitleBase.txt, data/funnyTips.txt),
// in any letter case, inside its zip too: "" when there is none.
std::string modDataFile(const std::string& modRoot, const std::string& name);
// A text file's lines, trimmed, the empty ones left out: at most maxLines,
// each cut to maxLen bytes (at the start of a letter).
std::vector<std::string> readTextLines(const std::string& path, size_t maxLines, size_t maxLen);

// A list by its name: the game's own, else the first of `found` with it.
// False when there is none or it cannot be read.
bool loadRatingList(const std::string& name, const std::vector<RatingListFile>& found, RatingList& out);

}  // namespace gh
