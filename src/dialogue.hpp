// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Psych Engine's dialogue (issue #104, with JS Engine's Dialogue Editor and
// Dialogue Portrait Editor): the files and DialogueBoxPsych.
//
//   - a dialogue, data/<song>/<name>.json: {"dialogue": [lines]}, each line
//     a portrait (a dialogue character), its expression (one of its
//     animations), the text, the box ("normal" or "angry"), the seconds a
//     letter takes and the sound its letters make (sounds/<name>, "dialogue"
//     when none);
//   - a dialogue character, images/dialogue/<name>.json: its picture
//     (images/dialogue/<image>.png and .xml), where it stands (left, center,
//     right), its position and scale and its animations, each with a talking
//     ("loop") and an idle prefix and their offsets.
//
// Box plays a dialogue as Psych's DialogueBoxPsych does: the screen fades
// white to half, the speech bubble opens (images/speech_bubble), the one
// speaking slides in while the others slide out, the text is typed letter by
// letter in Alphabet's plain letters (wrapped as Psych wraps them), ACCEPT
// finishes the line or goes on, BACK skips it all and the box closes by
// playing its opening backwards.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "scene.hpp"

namespace gh {
class SceneRenderer;
}

namespace gh::dialogue {

struct Line {
    std::string portrait = "bf", expression = "talk", text, boxState = "normal", sound;
    double speed = 0.05;  // seconds a letter
};

struct File {
    std::vector<Line> lines;
};

// Psych's parseDialogue: false when the text is no dialogue (a line that is
// not an object is left out, missing fields take Psych's defaults).
bool parse(std::string_view json, File& out);
// As Psych's Dialogue Editor saves it ({"dialogue": [...]}, tab indented).
std::string write(const File& f);

struct Anim {
    std::string anim, loopName, idleName;
    float loopX = 0, loopY = 0, idleX = 0, idleY = 0;
};

struct Character {
    std::string image = "BF_Dialogue";  // images/dialogue/<image>
    std::string pos = "left";           // dialogue_pos: left, center or right
    bool noAntialiasing = false;
    float x = 0, y = 0, scale = 1;
    std::vector<Anim> anims;
};

bool parseCharacter(std::string_view json, Character& out);
// As Psych's Dialogue Character Editor saves it; the fields of `oldText`
// it does not know are kept after its own.
std::string writeCharacter(const Character& c, const std::string& oldText = {});

// Psych's Alphabet rows for the plain letters at `scale`: a new row at each
// '\n' and, after spaces, where the next word would start past 65% of the
// screen (832 pixels). width(s) measures a run of letters.
std::vector<std::string> wrapRows(const std::string& text, float scale, const std::function<float(const std::string&)>& width);
// The letters Alphabet makes of s (spaces and new lines are none).
int letterCount(std::string_view s);

// A dialogue character as DialogueBoxPsych places it.
struct Portrait {
    std::string name;
    Character def;
    scene::Sprite sprite;
    float startingPos = 0;  // x (y for the centre ones) where it stands when it speaks
};

class Box {
public:
    struct Hooks {
        std::function<void(const std::string& sound, float volume)> sound;  // sounds/<sound>
        std::function<void(int count)> next;                                // onNextDialogue (1 for the first line)
        std::function<void(int count)> skip;                                // onSkipDialogue
        std::function<void()> fadeOutMusic;                                 // the dialogue's music, faded out on closing
        // The editors: a dialogue character as it is being edited instead of
        // its file (false: its file).
        std::function<bool(const std::string& name, Character& out)> character;
    };
    // `files`: where its pictures and JSON files are found (the song's mod,
    // then the copy's). An empty dialogue is finished at once.
    Box(const scene::Files& files, File d, Hooks hooks);
    // accept: ENTER / a tap; back: ESC (skips the whole dialogue).
    void update(double dt, bool accept, bool back);
    void draw(SceneRenderer& r) const;  // on the 1280x720 canvas, as camHUD
    bool finished() const { return done_; }
    bool closing() const { return ended_; }
    bool lineTyped() const { return typed_; }
    int lineShown() const { return current_ - 1; }  // the line on screen (0-based)
    // The editors: show line i at once (typed again), without the sounds.
    void showLine(int i);
    void setMuted(bool m) { muted_ = m; }
    // The editors: no white fade or "Press BACK to Skip", and the speech
    // bubble shown or not (JS Engine's H).
    void setEditorLook(bool on) { editorLook_ = on; }
    void setBubble(bool on) { noBubble_ = !on; }
    static constexpr const char* kIdleSuffix = "-IDLE";  // a portrait's idle animation: its name and this
    const std::vector<std::unique_ptr<Portrait>>& portraits() const { return chars_; }
    static constexpr float kTextX = 175, kTextY = 460, kLongTextAdd = 24, kTextScale = 0.7f;

private:
    void spawnCharacters();
    void startNext();
    void skipAll();
    void playPortrait(Portrait& p, const std::string& anim, bool idle);
    void updateBoxOffsets();
    void sound(const std::string& s, float v) const;

    const scene::Files& files_;
    scene::GraphicCache cache_;
    File d_;
    Hooks hooks_;
    scene::Sprite box_;
    bool haveBox_ = false, boxShown_ = false;
    std::vector<std::unique_ptr<Portrait>> chars_;
    int current_ = 0, last_ = -1, count_ = 0;
    std::string lastBoxType_;
    float fade_ = 0;
    bool ended_ = false, done_ = false, ignoreFrame_ = true, muted_ = false, editorLook_ = false, noBubble_ = false;
    // The line being typed.
    std::string text_, textSound_ = "dialogue";
    std::vector<std::string> rows_;
    int letters_ = 0, shown_ = 0;  // letters in the line, and shown so far
    int curLetter_ = -1;           // TypedAlphabet's _curLetter
    double delay_ = 0.05, timer_ = 0;
    bool typed_ = false;
    float textY_ = kTextY;
};

}  // namespace gh::dialogue
