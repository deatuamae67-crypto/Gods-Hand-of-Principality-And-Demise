// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// The Psych Engine characters in a list of asset folders: characters/*.json
// (Psych 0.4-0.7 and the mods) and data/characters/*.json (V-Slice), for
// Options > Characters... (issue #107): the game's own songs can be played
// with them, as with the game's own figures.
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace gh {

namespace psych {
struct CharacterDef;
}
namespace scene {
class Scene;
class Character;
using CharacterPtr = std::shared_ptr<Character>;
}  // namespace scene

struct CharacterFile {
    std::string name;  // as a chart names it: the file's name without .json
    std::string path;  // the JSON
    std::string root;  // the asset folder it was found in (one of the roots)
};

// Every character in these roots; of two with the same name (without case,
// as Windows sees them), the first root's, which is the one the game loads.
// Sorted by name without case; a folder reached twice is read once.
std::vector<CharacterFile> listCharacterFiles(const std::vector<std::string>& roots);

// A character's JSON as the game reads it: characters/<name>.json, then
// data/characters/<name>.json (V-Slice), then an older engine's hard-coded
// one (their images in the mod). path: the file ("" for a hard-coded one);
// text: what it holds.
bool loadCharacterDef(const scene::Scene& sc, const std::string& name, psych::CharacterDef& def, std::string& path, std::string& text,
                      std::string& err);
// Its atlases' names as Psych's "image" field writes them ("a,b").
std::string imageKeys(const psych::CharacterDef& def);
// The character as the play state builds it (Psych's Character), playing its
// first animation, or nullptr when its image cannot be found.
scene::CharacterPtr buildCharacter(scene::Scene& sc, const psych::CharacterDef& def, bool isPlayer, std::string& err);

// Stands a character where one of the game's figures stands (the game's own
// stage has no places for characters): its idle pose's lowest drawn pixel at
// feetY, that pose's middle at feetX. Leaves it in its idle pose.
void standCharacterAt(scene::Character& c, float feetX, float feetY);
// Puts it there as Psych Engine's stages would put it at BF's or Daddy
// Dearest's place (its file's position, made for that): its feet where
// BF's would be. A file made for some other place stands on the spot.
void placeCharacterAt(scene::Character& c, float feetX, float feetY);
// How tall its current frame is drawn (its picture, without the empty space).
float characterHeight(const scene::Character& c);
// Where its current frame's picture is drawn (no angle, no scroll): its left
// and right edges and its bottom. False with no frame.
bool drawnExtent(const scene::Character& c, float& left, float& right, float& bottom);

// The game's own figures (issue #115): the names their spritesheets have
// when written out (Options > Characters... > Export), and that a song's
// own figure is looked for by. -1: not one of them.
const char* castFileName(int charId);
int castIdOfFile(const std::string& name);

}  // namespace gh
