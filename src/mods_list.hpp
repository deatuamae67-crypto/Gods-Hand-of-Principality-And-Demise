// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The Mods menu's list (issue #104: "a Mods Manager from JS Engine and
// H-Slice"): the folders of mods/ in the order they load and which of them
// are on, kept as Psych keeps them - modsList.txt, "folder|1" or "folder|0"
// a line, here in mods/ - with what each one's pack.json says of it (name,
// description, colour, icon, whether it wants a restart); and the options a
// mod offers in data/settings.json with the values the player chose for them,
// which Lua's getModSetting reads.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gh::modslist {

struct Mod {
    std::string folder;         // its folder in mods/
    std::string name;           // mod.json's or pack.json's "name", else the folder's
    std::string desc;           // pack.json's "description" ("" none)
    uint32_t color = 0x665AFF;  // "color": [r, g, b], the menu's tint while it is chosen
    bool restart = false;       // "restart": Psych restarts the game when it moves or is toggled
    int iconFps = 10;           // "iconFramerate": pack.png's 150 x 150 frames a second
    std::string icon;           // pack.png, else pack-pixel.png (drawn without smoothing); "" none
    bool pixelIcon = false;
    bool hasSettings = false;   // data/settings.json: options of its own
    bool enabled = true;
};

// Psych's folders of mods/ that are not mods (the content of mods/ itself).
bool ignoredFolder(const std::string& name);

struct Entry {
    std::string folder;
    bool on = true;
};
std::vector<Entry> parseList(const std::string& text);  // modsList.txt's lines
std::string listText(const std::vector<Mod>& mods);    // and back

// mods/'s folders in modsList.txt's order, then those it does not name yet
// (on, by name): Psych's Mods.updateModList.
std::vector<Mod> load(const std::string& modsDir);
bool save(const std::string& modsDir, const std::vector<Mod>& mods);
// mods[from] moved to `to` as Psych moves it: below the last is the top, above
// the top the last. Returns its new place.
size_t moveTo(std::vector<Mod>& mods, size_t from, long to);

// ------------------------------------------------- a mod's own settings ----

struct Value {
    enum Kind : uint8_t { None, Bool, Number, Text, Keys } kind = None;
    bool b = false;
    double n = 0;
    std::string s;    // Text; Keys: the keyboard's key, as FlxKey names it ("SPACE", "A")
    std::string pad;  // Keys: the gamepad's button ("NONE")
    bool operator==(const Value&) const = default;
};

// One option of data/settings.json, as Psych's ModSettingsSubState reads it.
struct Setting {
    enum Type : uint8_t { Bool, Int, Float, Percent, String, Keybind } type = Bool;
    std::string name, desc, save;
    std::vector<std::string> options;  // String's choices
    double min = 0, max = 0, step = 1;
    bool hasMin = false, hasMax = false;
    int decimals = 1;
    std::string format = "%v";  // what is shown: %v the value, %d the default
    Value def;
    // One step left (dir -1) or right (+1): numbers by `step` within min and
    // max, a String's choices round, a Bool turned over.
    Value stepped(const Value& v, int dir) const;
    std::string shown(const Value& v) const;
};
std::vector<Setting> readSettings(const std::string& json);
std::string settingsFile(const std::string& modsDir, const std::string& folder);  // <mods>/<folder>/data/settings.json
// The mod a settings file is of: mods/<folder>/data/settings.json -> folder.
std::string folderOf(const std::string& settingsFile);

// The values players chose, by mod (one file, beside the game's settings).
void useFiles(const std::string& chosenFile, const std::string& modsDir);  // the game, at start: read it
Value chosen(const std::string& folder, const Setting& s);                 // the player's, else the default
void choose(const std::string& folder, const std::string& save, const Value& v);  // Value(): the default again
bool saveChosen();
// getModSetting: the player's value, else data/settings.json's (a keybind's
// keys). `file` "": the mod's own file (useFiles' mods folder).
bool lookup(std::string file, const std::string& folder, const std::string& save, Value& out);

}  // namespace gh::modslist
