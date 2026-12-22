// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Psych Engine's weeks (issue #104, with JS Engine's Week Editor): the
// weeks/<name>.json files of the mods, for Story Mode and the editor.
//
//   {"songs": [["Bopeebo", "dad", [146, 113, 253]], ...],
//    "weekCharacters": ["dad", "bf", "gf"], "weekBackground": "stage",
//    "weekBefore": "tutorial", "storyName": "Your New Week",
//    "weekName": "Custom Week", "freeplayColor": [146, 113, 253],
//    "startUnlocked": true, "hiddenUntilUnlocked": false,
//    "hideStoryMode": false, "hideFreeplay": false, "difficulties": ""}
//
// A week's pictures: images/storymenu/<file>.png (its name in the list),
// images/menubackgrounds/menu_<weekBackground>.png, the characters'
// images/menucharacters/<name>.json and images/menudifficulties/<diff>.png.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gh::weeks {

struct Song {
    std::string name, icon = "face";
    uint32_t color = 0x9271FD;  // 0xRRGGBB, Freeplay's background
};

struct Week {
    std::string file;  // weeks/<file>.json
    std::string root;  // the folder holding weeks/ (a mod's), "" for a new one
    std::string pack;  // the mod's folder in mods/ ("" for none)
    std::vector<Song> songs;
    std::array<std::string, 3> chars = {"dad", "bf", "gf"};
    std::string background = "stage", before = "tutorial", storyName = "Your New Week", weekName = "Custom Week";
    uint32_t freeplayColor = 0x9271FD;  // JS Engine's
    bool startUnlocked = true, hiddenUntilUnlocked = false, hideStoryMode = false, hideFreeplay = false;
    std::string difficulties;  // "Easy, Normal, Hard"; "" for those three
    std::string id() const { return pack + "/" + file; }
};

// Psych's WeekData: false when the text is no week (not an object).
// Missing fields keep Psych's new-week values.
bool parse(std::string_view json, Week& out);
// As the Week Editor saves it; the fields of `oldText` it does not know are
// kept after its own.
std::string write(const Week& w, const std::string& oldText = {});
// Psych's Difficulty.loadFromWeek: the names in `difficulties`, trimmed, the
// empty ones left out; Easy, Normal and Hard when it has none.
std::vector<std::string> difficultiesOf(const Week& w);
// Paths.formatToSongPath: spaces and ~&;:<># made '-', .,'"%?! removed, lower case.
std::string songPath(std::string_view name);
// Letters and digits only, lower case: how a week's song is matched to a
// song folder ("Dad Battle", "dad-battle" and "Dad_Battle" are the same).
std::string songKey(std::string_view name);

// A menu character (images/menucharacters/<name>.json).
struct MenuCharacter {
    std::string image, idleAnim = "M BF Idle", confirmAnim;
    float scale = 1, x = 0, y = 0;  // position: the offset
    bool flipX = false, antialiasing = true;
};
bool parseMenuCharacter(std::string_view json, MenuCharacter& out);

// The weeks in `roots` (each a folder that may hold weeks/; pack: its mod's
// folder in mods/), in order: each root's weekList.txt first, then its other
// .json files by name. A week name seen already in the same mod is skipped
// (Psych skips it in every mod; here two mods may each have a week1).
// Weeks that do not parse are left out and named in `bad`.
struct Root {
    std::string dir, pack;
};
std::vector<Week> scan(const std::vector<Root>& roots, std::vector<std::string>* bad = nullptr);

}  // namespace gh::weeks
