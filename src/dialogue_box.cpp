// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// DialogueBoxPsych (issue #104); the files are read in dialogue.cpp.

#include <algorithm>
#include <cmath>

#include "common.hpp"
#include "dialogue.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "psych.hpp"
#include "psych_menus.hpp"
#include "psych_ui.hpp"
#include "scene_draw.hpp"

namespace gh::dialogue {

namespace {

constexpr float kLeftCharX = -60, kRightCharX = -100, kCharY = 60, kOffsetPos = -600, kScroll = 4000;
constexpr float kDefaultScale = 0.7f;
constexpr const char* kIdle = Box::kIdleSuffix;
const char* const kBoxTypes[2] = {"normal", "angry"};

bool endsWith(const std::string& s, std::string_view e) { return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0; }

}  // namespace

// --------------------------------------------------------------------- box --

Box::Box(const scene::Files& files, File d, Hooks hooks) : files_(files), cache_(files), d_(std::move(d)), hooks_(std::move(hooks)) {
    if (d_.lines.empty()) {
        done_ = ended_ = true;
        return;
    }
    spawnCharacters();
    if (scene::GraphicPtr g = cache_.atlas("speech_bubble"); g && !g->frames.empty() && cache_.missing.empty()) {
        box_.setGraphic(g);
        const struct {
            const char* name;
            const char* prefix;
            bool loop;
        } anims[] = {{"normal", "speech bubble normal", true},
                     {"normalOpen", "Speech Bubble Normal Open", false},
                     {"angry", "AHH speech bubble", true},
                     {"angryOpen", "speech bubble loud open", false},
                     {"center-normal", "speech bubble middle", true},
                     {"center-normalOpen", "Speech Bubble Middle Open", false},
                     {"center-angry", "AHH Speech Bubble middle", true},
                     {"center-angryOpen", "speech bubble Middle loud open", false}};
        for (const auto& a : anims) {
            scene::Anim an;
            an.name = a.name;
            an.frames = psych::framesByPrefix(g->frames, a.prefix);
            an.fps = 24;
            an.loop = a.loop;
            if (!an.frames.empty()) box_.addAnim(std::move(an));
        }
        haveBox_ = !box_.anims.empty();
    }
    cache_.missing.clear();
    box_.x = 70;
    box_.y = 370;
    box_.scrollX = box_.scrollY = 0;
    if (haveBox_) {
        box_.play("normal", true);
        box_.setGraphicSize(box_.width * 0.9f, 0);
        box_.updateHitbox();
    }
    startNext();
}

void Box::sound(const std::string& s, float v) const {
    if (!muted_ && hooks_.sound && !s.empty()) hooks_.sound(s, v);
}

void Box::spawnCharacters() {
    std::vector<std::string> names;
    for (const Line& l : d_.lines)
        if (std::find(names.begin(), names.end(), l.portrait) == names.end()) names.push_back(l.portrait);
    for (const std::string& n : names) {
        auto p = std::make_unique<Portrait>();
        p->name = n;
        if (!(hooks_.character && hooks_.character(n, p->def))) {
            std::string text;
            std::string path = files_.find("images/dialogue/" + n + ".json");
            if (path.empty()) path = files_.find("images/dialogue/bf.json");
            if (!path.empty() && scene::readFile(path, text)) parseCharacter(text, p->def);
        }
        scene::Sprite& s = p->sprite;
        s.x = kLeftCharX + kOffsetPos;
        s.y = kCharY;
        s.scrollX = s.scrollY = 0;
        if (scene::GraphicPtr g = cache_.atlas("dialogue/" + p->def.image); g && !g->frames.empty()) {
            s.setGraphic(g);
            for (const Anim& a : p->def.anims) {
                scene::Anim loop, idle;
                loop.name = a.anim;
                loop.frames = psych::framesByPrefix(g->frames, a.loopName);
                loop.fps = 24;
                loop.loop = false;
                idle.name = a.anim + kIdle;
                idle.frames = psych::framesByPrefix(g->frames, a.idleName);
                idle.fps = 24;
                idle.loop = true;
                if (!a.loopName.empty() && !loop.frames.empty()) s.addAnim(std::move(loop));
                if (!a.idleName.empty() && !idle.frames.empty()) s.addAnim(std::move(idle));
            }
        }
        cache_.missing.clear();
        s.antialiasing = !p->def.noAntialiasing;
        s.setGraphicSize(s.width * kDefaultScale * p->def.scale, 0);
        s.updateHitbox();
        s.alpha = 0.00001f;
        float x = kLeftCharX, y = kCharY;
        bool saveY = false;
        if (p->def.pos == "center") {
            s.x = gfx::W / 2 - s.width / 2;
            y = s.y;
            s.y = gfx::H + 50;
            saveY = true;
        } else if (p->def.pos == "right") {
            x = gfx::W - s.width + kRightCharX;
            s.x = x - kOffsetPos;
        }
        x += p->def.x;
        y += p->def.y;
        s.x += p->def.x;
        s.y += p->def.y;
        p->startingPos = saveY ? y : x;
        chars_.push_back(std::move(p));
    }
}

void Box::playPortrait(Portrait& p, const std::string& animName, bool idle) {
    const Anim* found = nullptr;
    for (const Anim& a : p.def.anims)
        if (a.anim == animName) found = &a;
    if (!found && !p.def.anims.empty()) found = &p.def.anims.front();  // Psych picks one at random
    if (found && (found->loopName.empty() || found->loopName == found->idleName)) idle = true;
    if (found) {
        if (!p.sprite.play(idle ? found->anim + kIdle : found->anim, false)) p.sprite.play(found->anim + (idle ? "" : kIdle), false);
        p.sprite.offsetX = idle ? found->idleX : found->loopX;
        p.sprite.offsetY = idle ? found->idleY : found->loopY;
    } else {
        p.sprite.offsetX = p.sprite.offsetY = 0;
    }
}

void Box::updateBoxOffsets() {
    if (!haveBox_) return;
    box_.updateHitbox();
    const std::string n = box_.curAnimName();
    if (n.rfind("angry", 0) == 0) {
        box_.offsetX = 50;
        box_.offsetY = 65;
    } else if (n.rfind("center-angry", 0) == 0) {
        box_.offsetX = 50;
        box_.offsetY = 30;
    } else {
        box_.offsetX = 10;
        box_.offsetY = 0;
    }
    if (!box_.flipX) box_.offsetY += 10;
}

void Box::startNext() {
    if (current_ >= int(d_.lines.size())) return;
    Line& cur = d_.lines[size_t(current_)];
    if (cur.text.empty()) cur.text = " ";
    if (cur.boxState.empty()) cur.boxState = "normal";
    if (!std::isfinite(cur.speed)) cur.speed = 0.05;
    const std::string boxType = cur.boxState == "angry" ? "angry" : "normal";
    int character = 0;
    for (size_t i = 0; i < chars_.size(); ++i)
        if (chars_[i]->name == cur.portrait) {
            character = int(i);
            break;
        }
    boxShown_ = true;
    const std::string where = chars_.empty() ? std::string("left") : chars_[size_t(character)]->def.pos;
    const std::string prefix = where == "center" ? "center-" : "";
    if (character != last_) {
        box_.play(prefix + boxType + "Open", true);
        box_.flipX = where == "left";
        updateBoxOffsets();
    } else if (boxType != lastBoxType_) {
        box_.play(prefix + boxType, true);
        updateBoxOffsets();
    }
    last_ = character;
    lastBoxType_ = boxType;
    // The text, typed again.
    text_ = cur.text;
    delay_ = cur.speed;
    textSound_ = trim(cur.sound).empty() ? std::string("dialogue") : cur.sound;
    const float h = std::max(1.0f, psychUi().alphabetLetterHeight(false)) * kTextScale;
    const float letterH = psychUi().alphabetLetterHeight(false) > 0 ? h : 70.0f * kTextScale;
    rows_ = wrapRows(text_, kTextScale, [&](const std::string& w) { return pm::plainWidth(w, letterH); });
    letters_ = letterCount(text_);
    shown_ = 0;
    timer_ = 0;
    typed_ = false;
    curLetter_ = -1;
    textY_ = kTextY - (rows_.size() > 2 ? kLongTextAdd : 0);
    if (!chars_.empty()) {
        Portrait& p = *chars_[size_t(character)];
        playPortrait(p, cur.expression, typed_);
        if (scene::Anim* a = p.sprite.cur >= 0 && p.sprite.cur < int(p.sprite.anims.size()) ? &p.sprite.anims[size_t(p.sprite.cur)] : nullptr)
            a->fps = std::clamp(24.0 - ((cur.speed - 0.05) / 5.0) * 480.0, 12.0, 48.0);
    }
    ++current_;
    ++count_;
    if (hooks_.next) hooks_.next(count_);
}

void Box::showLine(int i) {
    if (d_.lines.empty()) return;
    current_ = std::clamp(i, 0, int(d_.lines.size()) - 1);
    ended_ = done_ = false;
    fade_ = 0.5f;
    ignoreFrame_ = false;
    const bool m = muted_;
    muted_ = true;
    startNext();
    muted_ = m;
}

void Box::skipAll() {
    ended_ = true;
    if (haveBox_) {
        std::string n = box_.curAnimName();
        if (endsWith(n, "Open")) n.resize(n.size() - 4);
        box_.play(n + "Open", true, true);  // the opening played backwards
        updateBoxOffsets();
    }
    if (hooks_.fadeOutMusic) hooks_.fadeOutMusic();
}

void Box::update(double dt, bool accept, bool back) {
    if (done_) return;
    for (auto& p : chars_) p->sprite.updateAnim(dt);
    if (haveBox_ && boxShown_) box_.updateAnim(dt);
    if (ignoreFrame_) {  // Psych keeps the first frame for loading the pictures
        ignoreFrame_ = false;
        return;
    }
    const float e = float(dt);
    if (!ended_) {
        fade_ = std::min(0.5f, fade_ + 0.5f * e);
        Portrait* speaking = last_ >= 0 && last_ < int(chars_.size()) ? chars_[size_t(last_)].get() : nullptr;
        if (accept || back) {
            if (!typed_ && !back) {
                shown_ = letters_;  // the rest of the line at once
                typed_ = true;
                sound(textSound_, 1);
                if (hooks_.skip) hooks_.skip(count_);
            } else if (back || current_ >= int(d_.lines.size())) {
                skipAll();
            } else {
                startNext();
            }
            sound("dialogueClose", 1);
        } else if (typed_) {
            if (speaking && speaking->sprite.finished && !endsWith(speaking->sprite.curAnimName(), kIdle))
                playPortrait(*speaking, speaking->sprite.curAnimName(), true);
        } else if (speaking && speaking->sprite.finished && speaking->sprite.cur >= 0) {
            speaking->sprite.play(speaking->sprite.curAnimName(), true);  // talks again while typing
        }
        if (haveBox_ && box_.finished) {
            const std::string n = box_.curAnimName();
            for (const char* t : kBoxTypes)
                for (const char* pre : {"", "center-"}) {
                    const std::string base = std::string(pre) + t;
                    if (n == base || n == base + "Open") box_.play(base, true);
                }
            updateBoxOffsets();
        }
        for (size_t i = 0; i < chars_.size(); ++i) {
            scene::Sprite& s = chars_[i]->sprite;
            const std::string& pos = chars_[i]->def.pos;
            const float start = chars_[i]->startingPos;
            if (int(i) != last_) {
                if (pos == "center") s.y = std::min(s.y + kScroll * e, start + gfx::H);
                else if (pos == "right") s.x = std::min(s.x + kScroll * e, start - kOffsetPos);
                else s.x = std::max(s.x - kScroll * e, start + kOffsetPos);
                s.alpha = std::max(0.00001f, s.alpha - 3 * e);
            } else {
                if (pos == "center") s.y = std::max(s.y - kScroll * e, start);
                else if (pos == "right") s.x = std::max(s.x - kScroll * e, start);
                else s.x = std::min(s.x + kScroll * e, start);
                s.alpha = std::min(1.0f, s.alpha + 3 * e);
            }
        }
        // TypedAlphabet: a letter each `delay` seconds, at most one a frame.
        if (!typed_ && !ended_) {
            timer_ += dt;
            if (timer_ >= delay_) {
                shown_ = std::min(letters_, curLetter_ + 2);
                if (!textSound_.empty() && (delay_ > 0.025 || curLetter_ % 2 == 0)) sound(textSound_, 1);
                ++curLetter_;
                if (curLetter_ >= letters_ - 1) {
                    typed_ = true;
                    shown_ = letters_;
                }
                timer_ = 0;
            }
        }
        return;
    }
    // Closing: the box plays its opening backwards, the fade and the characters go.
    if (boxShown_ && (!haveBox_ || box_.animFrame <= 0)) boxShown_ = false;
    fade_ = std::max(0.0f, fade_ - 0.5f * e);
    for (auto& p : chars_) {
        scene::Sprite& s = p->sprite;
        if (p->def.pos == "center") s.y += kScroll * e;
        else if (p->def.pos == "right") s.x += kScroll * e;
        else s.x -= kScroll * e;
        s.alpha = std::max(0.0f, s.alpha - 10 * e);
    }
    if (!boxShown_ && fade_ <= 0) done_ = true;
}

void Box::draw(SceneRenderer& r) const {
    if (done_) return;
    if (fade_ > 0 && !editorLook_) DrawRectangleRec({-10, -10, gfx::W + 20, gfx::H + 20}, gfx::fade(WHITE, fade_));
    for (const auto& p : chars_)
        if (p->sprite.alpha > 0.001f && p->sprite.graphic) r.drawLoose(p->sprite);
    if (boxShown_ && !noBubble_) {
        if (haveBox_) {
            r.drawLoose(box_);
        } else if (!ended_) {  // without the copy's speech bubble: a plain one
            const Rectangle b{70, 450, gfx::W - 140, 220};
            DrawRectangleRounded(b, 0.18f, 10, WHITE);
            DrawRectangleRoundedLinesEx(b, 0.18f, 10, 5, BLACK);
        }
    }
    if (ended_) return;
    // The text so far, row by row.
    const float fh = psychUi().alphabetLetterHeight(false);
    const float h = (fh > 0 ? fh : 70.0f) * kTextScale;
    int left = shown_;
    for (size_t i = 0; i < rows_.size() && left > 0; ++i) {
        const std::string& row = rows_[i];
        std::string part;
        for (size_t k = 0; k < row.size() && left > 0; ++k) {
            const unsigned char c = (unsigned char)row[k];
            part += row[k];
            if (c == ' ' || (c & 0xC0) == 0x80) continue;
            // the whole UTF-8 letter, then count it
            size_t more = 0;
            if ((c & 0xE0) == 0xC0) more = 1;
            else if ((c & 0xF0) == 0xE0) more = 2;
            else if ((c & 0xF8) == 0xF0) more = 3;
            for (size_t m = 0; m < more && k + 1 < row.size(); ++m) part += row[++k];
            --left;
        }
        i18n::Untranslated asIs;  // a mod's own words
        // Psych's Alphabet: plain letters stand on a line 110 (times the
        // scale) under the text's y, the letter A reaching up from it.
        pm::plain(part, kTextX, textY_ + (110.0f - (fh > 0 ? fh : 70.0f)) * kTextScale + float(i) * 85.0f * kTextScale, h);
    }
    if (!editorLook_) {
        i18n::Untranslated asIs;
        pm::vcr(std::string(i18n::tr("Press BACK to Skip")), gfx::W - 20, gfx::H - 30, 16, WHITE, 1, 2);
    }
}

}  // namespace gh::dialogue
