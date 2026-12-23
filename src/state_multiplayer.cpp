// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// MULTIPLAYER (issue #206): a room hosted here or joined (its code, its
// address, or found on the same network), and the room itself - who is in
// it, the chat, the song its leader picks, who is ready and has it, the
// voices - from where its song starts for everyone at once; and the room's
// live scores, drawn over a room's song and on its results.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app.hpp"
#include "common.hpp"
#include "gfx.hpp"
#include "i18n.hpp"
#include "line_edit.hpp"
#include "mp_net.hpp"
#include "mp_room.hpp"
#include "platform.hpp"
#include "pulseforge_ui.hpp"
#include "raylib.h"
#include "voice.hpp"

namespace gh {

using gfx::Align;
using gfx::fade;

namespace {

const Color kRoomAccent{233, 120, 214, 255};  // the rooms' pink

std::string myName() {
    const std::string& n = app().settings.mpName;
    return n.empty() ? std::string("Player") : n;
}

// Why the last room ended or could not be joined (shown on MULTIPLAYER).
std::string gRoomError;
std::string gPassword;  // typed on MULTIPLAYER: for the room hosted and the one joined

// A room's song: the player's modifiers kept aside, the room's speed instead
// (everyone plays at the leader's), no botplay or practice.
Modifiers gModsBefore;
bool gModsSaved = false;
void roomModifiers(float rate) {
    App& a = app();
    if (!gModsSaved) {
        gModsBefore = a.mods;
        gModsSaved = true;
    }
    a.mods.rate = rate > 0 ? double(rate) : 1.0;
    a.mods.practice = false;
    a.mods.botplay = a.autoRun.enabled && a.autoRun.mpBotplay;  // only a scripted run's (--mp-botplay)
}
void ownModifiers() {
    if (!gModsSaved) return;
    app().mods = gModsBefore;
    gModsSaved = false;
}

void leaveRoom() {
    mp::client().leave();
    if (mp::hostServer().running()) mp::hostServer().stop();
    ownModifiers();
}

// The song the room picked, in this game's library: its id, else its title.
const SongEntry* roomSong(const mp::SongPick& s) {
    const Library& lib = app().library;
    if (const SongEntry* e = lib.find(s.songId)) return e;
    const std::string want = toLower(trim(s.title));
    for (const SongEntry& e : lib.songs())
        if (toLower(trim(e.title)) == want) return &e;
    return nullptr;
}
// Its difficulty as this copy names it ("" when it has not got it).
std::string roomDiff(const SongEntry* e, const std::string& diff) {
    if (!e) return {};
    for (const std::string& d : e->diffs)
        if (toLower(d) == toLower(diff)) return d;
    return {};
}

// What the room says (its announcements, why it turned this player away,
// why the connection ended) comes in English from whichever copy hosts it:
// shown in this player's language, the names in it as they are.
std::string roomText(const std::string& s) {
    static const char* const kOne[] = {"%s joined.",          "%s joined and leads the room.", "%s starts.",
                                       "%s stopped the song.", "%s left.",                      "%s leads the room now.",
                                       "no such address: %s",  "nobody answered at %s",         "the room at %s refused the connection",
                                       "port %s is taken"};
    for (const char* f : kOne) {
        const std::string fs(f);
        const size_t at = fs.find("%s");
        const std::string pre = fs.substr(0, at), post = fs.substr(at + 2);
        if (s.size() > pre.size() + post.size() && s.compare(0, pre.size(), pre) == 0 &&
            s.compare(s.size() - post.size(), post.size(), post) == 0) {
            const std::string mid = s.substr(pre.size(), s.size() - pre.size() - post.size());
            return TextFormat(i18n::trf(f), mid.c_str());
        }
    }
    // "<name> picked <song> (<difficulty>)."
    const size_t p = s.find(" picked "), q = s.rfind(" (");
    if (p != std::string::npos && q != std::string::npos && q > p + 8 && s.size() > q + 4 && s.compare(s.size() - 2, 2, ").") == 0)
        return TextFormat(i18n::trf("%s picked %s (%s)."), s.substr(0, p).c_str(), s.substr(p + 8, q - p - 8).c_str(),
                          std::string(i18n::trText(s.substr(q + 2, s.size() - q - 4))).c_str());
    return std::string(i18n::trText(s));
}

// Scores as digits, any size: which is more.
bool scoreLess(const std::string& a, const std::string& b) {
    const bool na = !a.empty() && a[0] == '-', nb = !b.empty() && b[0] == '-';
    if (na != nb) return na;
    auto digits = [](const std::string& s) {
        size_t i = (!s.empty() && s[0] == '-') ? 1 : 0;
        while (i + 1 < s.size() && s[i] == '0') ++i;
        return s.substr(i);
    };
    const std::string da = digits(a), db = digits(b);
    const bool less = da.size() != db.size() ? da.size() < db.size() : da < db;
    return na ? (da != db && !less) : less;
}
// "12,345,678"; past 15 digits "1.2345e+20".
std::string scoreText(const std::string& s) {
    const bool neg = !s.empty() && s[0] == '-';
    std::string d = neg ? s.substr(1) : s;
    if (d.empty()) d = "0";
    if (d.size() > 15) {
        std::string m = d.substr(0, 1) + "." + d.substr(1, 4);
        return (neg ? "-" : "") + m + "e+" + std::to_string(d.size() - 1);
    }
    std::string out;
    for (size_t i = 0; i < d.size(); ++i) {
        if (i > 0 && (d.size() - i) % 3 == 0) out.push_back(',');
        out.push_back(d[i]);
    }
    return (neg ? "-" : "") + out;
}

// The players of a room's song, best first.
std::vector<mp::Player> ranking(const mp::Client::View& v) {
    std::vector<mp::Player> r;
    for (const mp::Player& p : v.players)
        if (p.inSong || p.songState != 0) r.push_back(p);
    std::stable_sort(r.begin(), r.end(), [](const mp::Player& x, const mp::Player& y) { return scoreLess(y.score, x.score); });
    return r;
}

// The voice's line: how it is set and whether this player is heard now.
std::string voiceLine() {
    const Settings& s = app().settings;
    if (s.voiceMode == 0) return std::string(i18n::tr("Voice chat off (Options)"));
    if (voice::micFailed()) return std::string(i18n::tr("Voice chat: no microphone could be opened (or it is not allowed)"));
    if (!voice::micOpen()) return std::string(i18n::tr("Voice chat: opening the microphone..."));
    const std::string key = app().touchMode ? std::string(i18n::tr("TALK")) : std::string(kVoiceKeyNames[clampv(s.voiceKey, 0, kVoiceKeyCount - 1)]);
    std::string how = s.voiceMode == 1 ? TextFormat(i18n::trf("Push-to-talk: hold %s"), key.c_str()) : std::string(i18n::tr("Open mic"));
    return how + (voice::talking() ? std::string("   ") + std::string(i18n::tr("TALKING")) : std::string());
}

// A level meter (0-1) at x, y.
void meter(float x, float y, float w, float h, float level, Color c) {
    DrawRectangleRec({x, y, w, h}, Color{20, 14, 34, 220});
    const float db = level > 1e-5f ? 20.0f * std::log10(level) : -100.0f;  // -60 dB to 0 dB
    const float f = clampv((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    DrawRectangleRec({x, y, w * f, h}, c);
    DrawRectangleLinesEx({x, y, w, h}, 1, fade(c, 0.6f));
}

// ============================================================ MULTIPLAYER ==

class MultiplayerState : public State {
public:
    bool wheelMoves() const override { return true; }
    bool keyReserved(int) const override { return typing_ != Field::None; }
    ~MultiplayerState() override { platform::lanListen(false); }
    void enter() override {
        ownModifiers();  // back from a room's song whose room is gone
        platform::lanListen(true);
        browser_.open();
        error_ = gRoomError;
        gRoomError.clear();
        addresses_ = mp::localAddresses();
        if (join_.empty()) join_ = app().settings.mpLastRoom;
    }
    void update(double) override {
        App& a = app();
        Input& in = a.input;
        rooms_ = browser_.poll();
        // Joining: into the room once it says welcome.
        if (waiting_) {
            const mp::Client::Status st = mp::client().status();
            if (st == mp::Client::Status::InRoom) {
                waiting_ = false;
                browser_.close();
                sfxPlay(Sfx::Confirm);
                a.change(makeLobby());
                return;
            }
            if (st == mp::Client::Status::Failed || st == mp::Client::Status::Closed || st == mp::Client::Status::Idle) {
                waiting_ = false;
                error_ = mp::client().error();
                if (error_.empty()) error_ = "the room could not be joined";
                if (mp::hostServer().running()) mp::hostServer().stop();
                sfxPlay(Sfx::Cancel);
            }
            if (in.back()) {
                waiting_ = false;
                leaveRoom();
                sfxPlay(Sfx::Cancel);
            }
            return;
        }
        if (asking_) {  // phones and tablets: the system's text box
            std::string text;
            const platform::TextAsk st = platform::textStatus(&text);
            if (st == platform::TextAsk::Done || st == platform::TextAsk::Cancelled) {
                const Field f = typing_;
                asking_ = false;
                typing_ = Field::None;
                platform::resetText();
                if (st == platform::TextAsk::Done) {
                    typed(f, text);
                    if (f == Field::Join && !join_.empty()) joinTyped();
                }
            }
            return;
        }
        if (typing_ != Field::None) {
            edit_.keys(in, {}, typing_ == Field::Name ? 24 : 200);
            edit_.mouseDrawn(in);
            if (in.pressed(KEY_ESCAPE)) {
                typing_ = Field::None;
                sfxPlay(Sfx::Cancel);
            } else if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {
                const Field f = typing_;
                typing_ = Field::None;
                typed(f, edit_.text);
                sfxPlay(Sfx::Confirm);
                if (f == Field::Join && !join_.empty()) joinTyped();
            }
            return;
        }
        const std::vector<Item> items = itemList();
        const int n = int(items.size());
        sel_ = clampv(sel_, 0, n - 1);
        if (in.up()) {
            sel_ = (sel_ + n - 1) % n;
            sfxPlay(Sfx::Scroll);
        }
        if (in.down()) {
            sel_ = (sel_ + 1) % n;
            sfxPlay(Sfx::Scroll);
        }
        if (in.back()) {
            browser_.close();
            sfxPlay(Sfx::Cancel);
            a.change(makeMainMenu());
            return;
        }
        if (in.accept()) {
            const Item& it = items[size_t(sel_)];
            sfxPlay(Sfx::Confirm);
            switch (it.kind) {
                case Kind::Name: startTyping(Field::Name, a.settings.mpName, "Your name"); break;
                case Kind::Password: startTyping(Field::Password, gPassword, "Room password"); break;
                case Kind::Join:
                    if (!join_.empty() && it.go) joinTyped();
                    else startTyping(Field::Join, join_, "Room code or address");
                    break;
                case Kind::Host: host(); break;
                case Kind::Lan:
                    if (it.room < rooms_.size()) connect(rooms_[it.room].address, rooms_[it.room].port);
                    break;
                case Kind::Back:
                    browser_.close();
                    a.change(makeMainMenu());
                    return;
            }
        }
    }
    void draw() override {
        App& a = app();
        const double now = a.now;
        gfx::beginCanvas();
        pf::background(now, kRoomAccent);
        pf::title("MULTIPLAYER", kRoomAccent);
        pf::hint(typing_ != Field::None ? "Type it   ENTER keep   ESC leave it" : "UP/DOWN select   ENTER accept   ESC back");
        pf::volume(kRoomAccent);
        const std::vector<Item> items = itemList();
        pf::panel({150, 118, 980, 400}, kRoomAccent);
        pf::rows(int(items.size()), [&](int i) { return items[size_t(i)].row; }, sel_, {150, 118, 980, 400}, 34, 1.3f, now, kRoomAccent);
        const pf::Palette p = pf::palette(kRoomAccent);
        float y = 532;
        if (typing_ != Field::None) {
            DrawRectangleRounded({150, y, 980, 48}, 0.3f, 8, Color{12, 8, 24, 235});
            DrawRectangleLinesEx({150, y, 980, 48}, 2, fade(kRoomAccent, 0.8f));
            pf::text(fieldTitle(), 170, y + 16, 1.2f, kRoomAccent);
            if (typing_ == Field::Password) {
                i18n::Untranslated asIs;
                pf::text(std::string(edit_.text.size(), '*'), 420, y + 16, 1.3f, WHITE);
            } else {
                edit_.drawText(gfx::FontId::Ui, 420, y + 10, 26, 690, WHITE);
            }
            y += 60;
        }
        if (waiting_) {
            pf::text(TextFormat(i18n::trf("Joining %s..."), target_.c_str()), 640, y + 10, 1.3f, p.title, Align::Center);
        } else if (!error_.empty()) {
            i18n::Untranslated asIs;
            for (const std::string& line : pf::wrap(std::string(i18n::tr("Not in a room:")) + " " + roomText(error_), 1.15f, 960)) {
                pf::text(line, 640, y + 8, 1.15f, pf::kBad, Align::Center);
                y += 22;
            }
        } else {
            for (const std::string& line :
                 pf::wrap(std::string(i18n::tr("Everyone needs the song the room plays. Rooms on this network show up by themselves; "
                                               "across the internet the host's router has to let port 47630 (TCP) through.")),
                          1.0f, 960)) {
                pf::text(line, 640, y + 8, 1.0f, p.muted, Align::Center);
                y += 20;
            }
        }
        std::string bar;
        for (const std::string& ad : addresses_) bar += (bar.empty() ? "" : "   ") + ad;
        {
            i18n::Untranslated asIs;
            pf::statusBar(bar.empty() ? std::string(i18n::tr("No network")) : std::string(i18n::tr("This device:")) + "  " + bar,
                          bar.empty() ? pf::kBad : pf::kGood, kRoomAccent);
        }
        gfx::endCanvas();
    }

private:
    enum class Kind { Name, Host, Password, Join, Lan, Back };
    enum class Field { None, Name, Password, Join };
    struct Item {
        Kind kind;
        pf::Row row;
        size_t room = 0;
        bool go = false;  // JOIN with a code typed: ENTER joins
    };
    std::vector<Item> itemList() const {
        std::vector<Item> v;
        const i18n::Untranslated asIs;
        v.push_back({Kind::Name, {std::string(i18n::tr("YOUR NAME")), myName()}});
        v.push_back({Kind::Host, {std::string(i18n::tr("HOST A ROOM")), std::string(i18n::tr("others join you"))}});
        v.push_back({Kind::Password, {std::string(i18n::tr("  Room password")), gPassword.empty() ? std::string(i18n::tr("none (anyone can join)"))
                                                                                                  : std::string(gPassword.size(), '*')}});
        Item j{Kind::Join, {std::string(i18n::tr("JOIN A ROOM")), join_.empty() ? std::string(i18n::tr("type its code or address")) : join_}};
        j.go = !join_.empty();
        v.push_back(j);
        if (!join_.empty()) v.push_back({Kind::Join, {std::string(i18n::tr("  Change the code or address")), ""}});
        for (size_t i = 0; i < rooms_.size(); ++i) {
            const mp::LanRoom& r = rooms_[i];
            Item it{Kind::Lan, {std::string(i18n::tr("ON THIS NETWORK:")) + " " + r.name,
                                TextFormat(i18n::trf(r.players == 1 ? "%d player" : "%d players"), r.players)}};
            it.room = i;
            v.push_back(it);
        }
        v.push_back({Kind::Back, {std::string(i18n::tr("BACK")), ""}});
        // The second JOIN row edits; the first joins.
        for (size_t i = 1; i < v.size(); ++i)
            if (v[i].kind == Kind::Join && v[i - 1].kind == Kind::Join) v[i].go = false;
        return v;
    }
    const char* fieldTitle() const {
        return typing_ == Field::Name ? "YOUR NAME" : typing_ == Field::Password ? "ROOM PASSWORD" : "CODE OR ADDRESS";
    }
    void startTyping(Field f, const std::string& now, const char* title) {
        typing_ = f;
        if (platform::textBoxes() && platform::askText(std::string(i18n::tr(title)), now)) {
            asking_ = true;
            return;
        }
        edit_.set(now, true);
    }
    void typed(Field f, const std::string& text) {
        App& a = app();
        if (f == Field::Name) {
            a.settings.mpName = mpNameClean(text);
            a.saveSettings();
        } else if (f == Field::Password) {
            gPassword = ytWatermarkClean(text);
            if (gPassword.size() > 64) gPassword.resize(64);
        } else if (f == Field::Join) {
            join_ = trim(ytWatermarkClean(text));
        }
    }
    void joinTyped() {
        std::string host;
        uint16_t port = 0;
        if (!mp::parseRoom(join_, host, port)) {
            error_ = "that code is not a room's: check its letters";
            sfxPlay(Sfx::Cancel);
            return;
        }
        app().settings.mpLastRoom = join_;
        app().saveSettings();
        connect(host, port);
    }
    void connect(const std::string& host, uint16_t port) {
        error_.clear();
        target_ = host + ":" + std::to_string(port);
        mp::client().connect(host, port, myName(), gPassword);
        waiting_ = true;
    }
    void host() {
        std::string err;
        mp::Server& s = mp::hostServer();
        if (s.running()) s.stop();
        if (!s.start(mp::kPort, myName() + "'s room", gPassword, err)) {
            error_ = err;
            sfxPlay(Sfx::Cancel);
            return;
        }
        error_.clear();
        target_ = std::string(i18n::tr("your room"));
        mp::client().connect("127.0.0.1", s.port(), myName(), gPassword, s.hostKey());
        waiting_ = true;
    }

    mp::LanBrowser browser_;
    std::vector<mp::LanRoom> rooms_;
    std::vector<std::string> addresses_;
    int sel_ = 1;
    Field typing_ = Field::None;
    bool asking_ = false, waiting_ = false;
    LineEdit edit_;
    std::string join_, error_, target_;
};

// ================================================================== Lobby ==

class LobbyState : public State {
public:
    bool keyReserved(int) const override { return chatting_; }
    TouchLayout touchLayout() const override {
        TouchLayout t;
        if (chatting_) return t;
        const Settings& s = app().settings;
        if (s.voiceMode == 1) t.keys.push_back({"TALK", kVoiceKeys[clampv(s.voiceKey, 0, kVoiceKeyCount - 1)]});
        t.keys.push_back({"CHAT", KEY_C});
        t.keys.push_back({"READY", KEY_R});
        if (host_ && songOn()) t.keys.push_back({"STOP", KEY_S});  // the room's song, for everyone
        else if (host_) {
            t.keys.push_back({"PICK SONG", KEY_P});
            t.keys.push_back({"START", KEY_S});
        }
        if (host_) t.keys.push_back({"KICK", KEY_K});
        t.keys.push_back({"MUTE", KEY_M});
        return t;
    }
    void presence(discord::Activity& d) const override { d.details = "In a multiplayer room"; }
    void enter() override {
        ownModifiers();  // back from a room's song: the player's own again
        addresses_ = mp::localAddresses();
        seenChat_ = mp::client().chatCount();
    }
    void update(double) override {
        App& a = app();
        Input& in = a.input;
        mp::Client& c = mp::client();
        if (!c.inRoom()) {
            gRoomError = c.error();
            if (gRoomError.empty()) gRoomError = "you left the room";
            leaveRoom();
            sfxPlay(Sfx::Cancel);
            a.change(makeMultiplayer());
            return;
        }
        view_ = c.view();
        host_ = view_.host;
        // The song picked: whether this copy has it, said to the room once a pick.
        if (view_.song.seq != checkedSeq_) {
            checkedSeq_ = view_.song.seq;
            const SongEntry* e = roomSong(view_.song);
            haveSong_ = e && !roomDiff(e, view_.song.diff).empty();
            if (view_.song.seq) c.hasSong(view_.song.seq, haveSong_);
        }
        // The song starts: for this player too when it has it.
        mp::SongPick song;
        double at = 0;
        if (c.takeStart(song, at)) {
            const SongEntry* e = roomSong(song);
            const std::string diff = roomDiff(e, song.diff);
            if (e && !diff.empty()) {
                PlayRequest r;
                r.songId = e->id;
                r.diff = diff;
                r.mp = true;
                r.mpStartAt = at;
                roomModifiers(song.rate);
                a.stopMenuMusic();
                a.change(makePlay(r));
                return;
            }
            a.notify(std::string(i18n::tr("You do not have the room's song: its scores are shown here as they play.")), 8.0);
        }
        c.takeAbort();
        const uint64_t chats = c.chatCount();
        if (chats != seenChat_) {
            seenChat_ = chats;
            sfxPlay(Sfx::Scroll);
        }
        if (asking_) {
            std::string text;
            const platform::TextAsk st = platform::textStatus(&text);
            if (st == platform::TextAsk::Done || st == platform::TextAsk::Cancelled) {
                asking_ = false;
                chatting_ = false;
                platform::resetText();
                if (st == platform::TextAsk::Done) c.say(text);
            }
            return;
        }
        if (chatting_) {
            chat_.keys(in, {}, 300);
            chat_.mouseDrawn(in);
            if (in.pressed(KEY_ESCAPE)) {
                chatting_ = false;
            } else if (in.pressed(KEY_ENTER) || in.pressed(KEY_KP_ENTER)) {
                c.say(chat_.text);
                chat_.set("");
                chatting_ = false;
            }
            return;
        }
        const int n = int(view_.players.size());
        sel_ = n > 0 ? clampv(sel_, 0, n - 1) : 0;
        if (in.up() && n > 0) {
            sel_ = (sel_ + n - 1) % n;
            sfxPlay(Sfx::Scroll);
        }
        if (in.down() && n > 0) {
            sel_ = (sel_ + 1) % n;
            sfxPlay(Sfx::Scroll);
        }
        const mp::Player* chosen = n > 0 ? &view_.players[size_t(sel_)] : nullptr;
        const bool other = chosen && chosen->id != view_.me;
        if (other && (in.left() || in.right())) {  // that player's voice: quieter or louder
            const float v = voice::peerVolume(chosen->id) + (in.left() ? -0.25f : 0.25f);
            voice::setPeerVolume(chosen->id, clampv(v, 0.0f, 2.0f));
            sfxPlay(Sfx::Scroll);
        }
        if (other && in.pressed(KEY_M)) {
            voice::setPeerMuted(chosen->id, !voice::peerMuted(chosen->id));
            sfxPlay(Sfx::Confirm);
        }
        if (in.pressed(KEY_C) || in.pressed(KEY_SLASH)) {
            if (platform::textBoxes() && platform::askText(std::string(i18n::tr("Chat")), "")) asking_ = true;
            chatting_ = true;
            chat_.set("");
            return;
        }
        const mp::Player* me = mp::client().findIn(view_, view_.me);
        if (in.pressed(KEY_R)) {
            c.setReady(!(me && me->ready));
            sfxPlay(Sfx::Confirm);
        }
        // While the room's song is played the leader cannot pick or start
        // another: S stops it for everyone (one left at a pause menu would
        // keep the room waiting).
        if (host_ && in.pressed(KEY_P)) songOn() ? busy() : pick();
        if (host_ && in.pressed(KEY_S)) {
            if (songOn()) {
                mp::client().abort();
                sfxPlay(Sfx::Cancel);
            } else start();
        }
        if (host_ && other && in.pressed(KEY_K)) {
            c.kick(chosen->id);
            sfxPlay(Sfx::Cancel);
        }
        if (in.enter()) {  // ENTER: the leader picks, then starts; the others say they are ready
            if (host_) songOn() ? busy() : view_.song.seq ? start() : pick();
            else {
                c.setReady(!(me && me->ready));
                sfxPlay(Sfx::Confirm);
            }
        }
        if (in.back()) {
            gRoomError = mp::hostServer().running() ? "you closed your room" : "you left the room";
            leaveRoom();
            sfxPlay(Sfx::Cancel);
            a.change(makeMultiplayer());
        }
    }
    void draw() override {
        App& a = app();
        const double now = a.now;
        gfx::beginCanvas();
        pf::background(now, kRoomAccent);
        pf::title("ROOM", kRoomAccent);
        const bool mine = mp::hostServer().running();  // hosted here: leaving closes it
        const bool playing = songOn();
        pf::hint(chatting_                   ? "Type   ENTER send   ESC leave it"
                 : host_ && playing && mine ? "C chat   S stop the song   M mute   LEFT/RIGHT their volume   K kick   ESC close the room"
                 : host_ && playing         ? "C chat   S stop the song   M mute   LEFT/RIGHT their volume   K kick   ESC leave"
                 : host_ && mine            ? "C chat   P pick song   S start   R ready   M mute   LEFT/RIGHT their volume   K kick   ESC close the room"
                 : host_                    ? "C chat   P pick song   S start   R ready   M mute   LEFT/RIGHT their volume   K kick   ESC leave"
                                            : "C chat   R ready   M mute   LEFT/RIGHT their volume   ESC leave");
        pf::volume(kRoomAccent);
        const pf::Palette p = pf::palette(kRoomAccent);
        const i18n::Untranslated asIs;

        // Who is in the room.
        const Rectangle left{40, 118, 600, 470};
        pf::panel(left, kRoomAccent);
        pf::text(view_.room, left.x + 16, left.y + 10, 1.5f, kRoomAccent);
        pf::text(TextFormat(i18n::trf("%d / %d players"), int(view_.players.size()), mp::kMaxPlayers), left.x + left.width - 16,
                 left.y + 12, 1.1f, p.muted, Align::Right);
        pf::rows(
            int(view_.players.size()),
            [&](int i) {
                const mp::Player& pl = view_.players[size_t(i)];
                pf::Row r;
                r.text = pl.name + (pl.id == view_.me ? std::string(" ") + std::string(i18n::tr("(you)")) : std::string());
                std::string v;
                if (pl.inSong || pl.songState != 0) {
                    v = scoreText(pl.score) + TextFormat("  %.2f%%", pl.acc);
                    if (pl.songState == 1) v += std::string("  ") + std::string(i18n::tr("done"));
                    else if (pl.songState == 2) v += std::string("  ") + std::string(i18n::tr("out"));
                } else {
                    if (pl.host) v += std::string(i18n::tr("LEADER")) + "  ";
                    if (pl.ready) v += std::string(i18n::tr("READY")) + "  ";
                    if (view_.song.seq) v += std::string(i18n::tr(pl.hasSong == 1 ? "has the song" : pl.hasSong == 0 ? "no song" : "..."));
                    const int ping = pl.id == view_.me ? view_.pingMs : pl.pingMs;  // this player's own: measured here
                    if (ping >= 0) v += TextFormat("  %d ms", ping);
                }
                if (pl.id != view_.me && voice::peerMuted(pl.id)) v += std::string("  ") + std::string(i18n::tr("MUTED"));
                else if (pl.id != view_.me && std::fabs(voice::peerVolume(pl.id) - 1.0f) > 0.01f)
                    v += TextFormat("  %d%%", int(std::lround(voice::peerVolume(pl.id) * 100)));
                r.value = v;
                r.valueColor = pl.ready ? pf::kGood : Color{0, 0, 0, 0};
                return r;
            },
            sel_, {left.x, left.y + 40, left.width, left.height - 50}, 32, 1.1f, now, kRoomAccent);
        // Who is talking: a light by the name.
        for (size_t i = 0; i < view_.players.size() && i < 13; ++i) {
            const mp::Player& pl = view_.players[i];
            const bool on = pl.id == view_.me ? voice::talking() : voice::peerTalking(pl.id);
            if (on) DrawCircle(int(left.x + 10), int(left.y + 40 + 16 + 32 * float(i)), 5, pf::kGood);
        }

        // The song.
        const Rectangle song{660, 118, 580, 180};
        pf::panel(song, kRoomAccent);
        pf::text(std::string(i18n::tr("SONG")), song.x + 16, song.y + 10, 1.2f, kRoomAccent);
        if (view_.song.seq == 0) {
            pf::text(std::string(i18n::tr(host_ ? "None yet: P picks one" : "None yet: the room's leader picks it")), song.x + 16,
                     song.y + 48, 1.25f, p.muted);
        } else {
            pf::text(pf::fit(view_.song.title, 1.6f, song.width - 32), song.x + 16, song.y + 44, 1.6f, p.title);
            std::string d = std::string(i18n::trText(view_.song.diff));
            if (std::fabs(view_.song.rate - 1.0f) > 1e-3f) d += TextFormat("  %.2fx", view_.song.rate);
            pf::text(d, song.x + 16, song.y + 80, 1.2f, p.text);
            pf::text(std::string(i18n::tr(haveSong_ ? "You have it" : "You do not have it: copy it into songs/ or mods/")), song.x + 16,
                     song.y + 108, 1.0f, haveSong_ ? pf::kGood : pf::kBad);
            if (playing) pf::text(std::string(i18n::tr("Being played: the scores are on the left")), song.x + 16, song.y + 132, 1.0f, kRoomAccent);
        }
        // The room's address, for the others (when this device hosts it).
        if (mp::hostServer().running()) {
            float y = song.y + song.height - 26;
            for (size_t i = 0; i < addresses_.size() && i < 1; ++i) {
                const std::string code = mp::roomCode(addresses_[i], mp::hostServer().port());
                pf::text(std::string(i18n::tr("CODE")) + " " + code + "   " + addresses_[i] + ":" + std::to_string(mp::hostServer().port()), song.x + 16,
                         y, 1.05f, pf::kGood);
            }
        }

        // The chat.
        const Rectangle box{660, 310, 580, 278};
        pf::panel(box, kRoomAccent);
        const std::vector<mp::ChatLine> lines = mp::client().chat(40);
        std::vector<std::pair<std::string, Color>> shown;
        for (const mp::ChatLine& l : lines) {
            const std::string t = l.from == 0 ? roomText(l.text) : l.name + ": " + l.text;
            for (const std::string& w : pf::wrap(t, 1.0f, box.width - 28)) shown.push_back({w, l.from == 0 ? p.muted : p.text});
        }
        const int rowsFit = int((box.height - (chatting_ ? 60 : 20)) / 20);
        const size_t from = shown.size() > size_t(rowsFit) ? shown.size() - size_t(rowsFit) : 0;
        float y = box.y + 10;
        for (size_t i = from; i < shown.size(); ++i, y += 20) pf::text(shown[i].first, box.x + 14, y, 1.0f, shown[i].second);
        if (chatting_) {
            DrawRectangleRec({box.x + 8, box.y + box.height - 44, box.width - 16, 36}, Color{12, 8, 24, 240});
            DrawRectangleLinesEx({box.x + 8, box.y + box.height - 44, box.width - 16, 36}, 1, kRoomAccent);
            chat_.drawText(gfx::FontId::Ui, box.x + 16, box.y + box.height - 40, 22, box.width - 32, WHITE);
        } else if (shown.empty()) {
            pf::text(std::string(i18n::tr(a.touchMode ? "CHAT writes to the room" : "C writes to the room")), box.x + 14, box.y + 12, 1.0f, p.muted);
        }

        // The voice.
        const std::string vl = voiceLine();
        pf::statusBar(vl, voice::talking() ? pf::kGood : voice::micFailed() ? pf::kBad : p.muted, kRoomAccent);
        if (voice::micOpen()) meter(1060, gfx::H - 26, 170, 12, voice::micLevel(), voice::talking() ? pf::kGood : kRoomAccent);
        gfx::endCanvas();
    }

private:
    void pick() {
        sfxPlay(Sfx::Confirm);
        app().songListMode = App::SongListMode::MpPick;
        app().change(makeFreeplay());
    }
    // Someone in the room is playing its song.
    bool songOn() const {
        return std::any_of(view_.players.begin(), view_.players.end(), [](const mp::Player& x) { return x.inSong; });
    }
    void busy() {
        app().notify(std::string(i18n::tr(app().touchMode ? "The room's song is being played: wait for its end, or STOP stops it."
                                                          : "The room's song is being played: wait for its end, or S stops it.")));
        sfxPlay(Sfx::Cancel);
    }
    void start() {
        if (!view_.song.seq) {
            pick();
            return;
        }
        if (!haveSong_) {
            app().notify(std::string(i18n::tr("You do not have that song: pick one you have.")));
            sfxPlay(Sfx::Cancel);
            return;
        }
        mp::client().start();
        sfxPlay(Sfx::Confirm);
    }

    mp::Client::View view_;
    std::vector<std::string> addresses_;
    bool host_ = false, haveSong_ = false, chatting_ = false, asking_ = false;
    uint32_t checkedSeq_ = ~0u;
    uint64_t seenChat_ = 0;
    int sel_ = 0;
    LineEdit chat_;
};

}  // namespace

std::unique_ptr<State> makeMultiplayer() {
    if (mp::client().inRoom()) return std::make_unique<LobbyState>();
    return std::make_unique<MultiplayerState>();
}
std::unique_ptr<State> makeLobby() { return std::make_unique<LobbyState>(); }

// A room's song: everyone's score, accuracy and misses, best first, in a box
// from (x, y) `w` wide; `size`: the letters' scale.
void drawRoomScores(float x, float y, float w, float size) {
    const mp::Client::View v = mp::client().view();
    const std::vector<mp::Player> r = ranking(v);
    if (r.empty()) return;
    const i18n::Untranslated asIs;
    const float lh = 12.0f * size + 6.0f;
    const size_t n = std::min<size_t>(r.size(), 8);
    DrawRectangleRounded({x, y, w, lh * float(n) + 30.0f * size / 1.2f}, 0.15f, 6, Color{8, 6, 18, 170});
    pf::text(std::string(i18n::tr("ROOM")), x + 10, y + 6, size, kRoomAccent);
    float ly = y + 8 + 14.0f * size;
    for (size_t i = 0; i < n; ++i, ly += lh) {
        const mp::Player& p = r[i];
        const bool me = p.id == v.me;
        const Color c = me ? Color{255, 240, 150, 255} : p.songState == 2 ? Color{170, 150, 170, 255} : WHITE;
        pf::text(pf::fit(std::to_string(i + 1) + ". " + p.name, size, w * 0.42f), x + 10, ly, size, c);
        std::string val = scoreText(p.score) + TextFormat("  %.2f%%  ", p.acc) + TextFormat(i18n::trf("%s misses"), p.misses.c_str());
        pf::text(pf::fit(val, size * 0.9f, w * 0.56f), x + w - 10, ly + 1, size * 0.9f, c, Align::Right);
        if (voice::peerTalking(p.id) || (me && voice::talking())) DrawCircle(int(x + 5), int(ly + 5 * size), 3, pf::kGood);
    }
}

}  // namespace gh
