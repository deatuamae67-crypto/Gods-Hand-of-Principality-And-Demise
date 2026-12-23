// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Multiplayer and voice chat (issue #206): the messages' bytes, room codes
// and addresses, whole messages over a real connection (cut anywhere), a
// room on this computer with two players (who leads it, chat, the song
// picked, the start set for both, scores, voice passed to the other only,
// a kick, leaving), the LAN's room list, and voice's coder.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "mp_net.hpp"
#include "mp_room.hpp"
#include "voice_codec.hpp"

using namespace gh;

extern int g_fail, g_pass;
#define MCHECK(cond)                                                                   \
    do {                                                                               \
        if (cond) ++g_pass;                                                            \
        else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

namespace {

void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

template <class F>
bool waitFor(F f, double seconds = 5.0) {
    const double until = mp::steadyNow() + seconds;
    while (mp::steadyNow() < until) {
        if (f()) return true;
        nap(5);
    }
    return f();
}

void testBytes() {
    mp::Writer w;
    w.u8(200).u16(65000).u32(4000000000u).u64(0x0123456789ABCDEFull).f32(-2.5f).str("héllo").str(std::string(5000, 'x'), 10).raw("end");
    mp::Reader r(w.b);
    MCHECK(r.u8() == 200);
    MCHECK(r.u16() == 65000);
    MCHECK(r.u32() == 4000000000u);
    MCHECK(r.u64() == 0x0123456789ABCDEFull);
    MCHECK(r.f32() == -2.5f);
    MCHECK(r.str() == "héllo");
    MCHECK(r.str() == std::string(10, 'x'));
    MCHECK(r.rest() == "end");
    MCHECK(r.ok);
    mp::Reader shortOne(std::string_view(w.b).substr(0, 5));
    shortOne.u8();
    shortOne.u64();  // past the end
    MCHECK(!shortOne.ok);
    mp::Reader badStr(mp::Writer().u16(50).raw("abc").b);
    MCHECK(badStr.str().empty() && !badStr.ok);
    // Names: no control characters, cut whole letters, never empty.
    MCHECK(mp::cleanName("  Bo\x01" "b\t ") == "Bob");
    MCHECK(mp::cleanName("") == "Player");
    MCHECK(mp::cleanName("\x02\x03") == "Player");
    MCHECK(mp::cleanName("ééééé", 5) == "éé");  // 2 bytes each: the third does not fit
    MCHECK(mp::cleanName("ab\xff" "cd") == "abcd");  // not UTF-8: left out
}

void testRoomCodes() {
    const std::pair<const char*, uint16_t> rooms[] = {
        {"192.168.1.23", 47630}, {"10.0.0.2", 47639}, {"172.16.254.1", 1}, {"255.255.255.254", 65535}, {"84.91.3.200", 50000}};
    for (const auto& [ip, port] : rooms) {
        const std::string code = mp::roomCode(ip, port);
        MCHECK(code.size() == 11 && code[5] == '-');
        std::string host;
        uint16_t p = 0;
        MCHECK(mp::parseRoom(code, host, p) && host == ip && p == port);
        // Typed loosely: small letters, no dash, spaces; O for 0, I or L for 1.
        std::string loose;
        for (const char c : code)
            if (c != '-') loose.push_back(char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
        for (char& c : loose) {
            if (c == '0') c = 'o';
            else if (c == '1') c = 'l';
        }
        loose.insert(3, " ");
        MCHECK(mp::parseRoom(loose, host, p) && host == ip && p == port);
    }
    // No letter of a code can be I, L, O or U.
    const std::string many = mp::roomCode("1.1.1.1", 4444) + mp::roomCode("200.100.50.25", 1234);
    MCHECK(many.find_first_of("ILOU") == std::string::npos);
    // A typo is mostly caught (the spare bits): of every one-letter change, most are refused.
    {
        const std::string code = mp::roomCode("192.168.1.23", 47630);
        int refused = 0, tried = 0;
        const std::string letters = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
        for (size_t i = 0; i < code.size(); ++i) {
            if (code[i] == '-') continue;
            for (const char c : letters) {
                if (c == code[i]) continue;
                std::string t = code;
                t[i] = c;
                std::string host;
                uint16_t p = 0;
                ++tried;
                if (!mp::parseRoom(t, host, p) || host != "192.168.1.23" || p != 47630) ++refused;
            }
        }
        MCHECK(refused == tried);  // a changed letter is never the same room
        int caught = 0;
        for (size_t i = 0; i < code.size(); ++i) {
            if (code[i] == '-') continue;
            for (const char c : letters) {
                if (c == code[i]) continue;
                std::string t = code;
                t[i] = c;
                std::string host;
                uint16_t p = 0;
                if (!mp::parseRoom(t, host, p)) ++caught;
            }
        }
        MCHECK(caught * 2 > tried);  // most are not a room at all
    }
    std::string host;
    uint16_t p = 0;
    MCHECK(mp::parseRoom("192.168.0.4", host, p) && host == "192.168.0.4" && p == mp::kPort);
    MCHECK(mp::parseRoom(" 192.168.0.4:5000 ", host, p) && host == "192.168.0.4" && p == 5000);
    MCHECK(mp::parseRoom("[::1]:6000", host, p) && host == "::1" && p == 6000);
    MCHECK(mp::parseRoom("[fe80::1]", host, p) && host == "fe80::1" && p == mp::kPort);
    MCHECK(mp::parseRoom("fe80::2", host, p) && host == "fe80::2" && p == mp::kPort);
    MCHECK(mp::parseRoom("my-pc.local:47632", host, p) && host == "my-pc.local" && p == 47632);
    MCHECK(!mp::parseRoom("host:0", host, p));
    MCHECK(!mp::parseRoom("host:99999", host, p));
    MCHECK(!mp::parseRoom("   ", host, p));
    MCHECK(mp::roomCode("not an address", 1).empty());
}

// Two connections on this computer: whole messages whatever the reads cut.
void testFraming() {
    mp::netInit();
    mp::Listener l;
    std::string err;
    uint16_t port = 0;
    for (uint16_t p = 47700; p < 47760 && !port; ++p)
        if (l.listen(p, err)) port = p;
    MCHECK(port != 0);
    if (!port) return;
    auto a = mp::connectTo("127.0.0.1", port, 3000, err);
    MCHECK(a != nullptr);
    if (!a) return;
    std::unique_ptr<mp::Conn> b;
    MCHECK(waitFor([&] { return (b = l.accept()) != nullptr; }));
    if (!b) return;
    MCHECK(b->peer() == "127.0.0.1");
    const std::string big(60000, 'z');
    for (int i = 0; i < 50; ++i) a->send(uint8_t(i + 1), "msg " + std::to_string(i));
    a->send(99, big);
    a->send(100, "");
    std::vector<std::pair<uint8_t, std::string>> got;
    MCHECK(waitFor([&] {
        a->flush();
        b->pump(got);
        return got.size() >= 52;
    }));
    MCHECK(got.size() == 52);
    if (got.size() == 52) {
        bool same = true;
        for (int i = 0; i < 50; ++i) same = same && got[size_t(i)].first == i + 1 && got[size_t(i)].second == "msg " + std::to_string(i);
        MCHECK(same);
        MCHECK(got[50].first == 99 && got[50].second == big);
        MCHECK(got[51].first == 100 && got[51].second.empty());
    }
    // The other way, then a close: what came before it is still read.
    b->send(7, "last words");
    b->flush();
    b->close();
    got.clear();
    bool ended = false;
    MCHECK(waitFor([&] {
        ended = !a->pump(got);
        return ended;
    }));
    MCHECK(got.size() == 1 && got[0].second == "last words");
    MCHECK(!a->open());
    // Nobody at a port: refused or timed out, with a reason.
    mp::Listener gone;
    uint16_t free = 0;
    for (uint16_t p = 47760; p < 47790 && !free; ++p)
        if (gone.listen(p, err)) free = p;
    gone.close();
    if (free) {
        err.clear();
        auto none = mp::connectTo("127.0.0.1", free, 1500, err);
        MCHECK(none == nullptr && !err.empty());
    }
}

void testRoom() {
    mp::Server room;
    std::string err;
    MCHECK(room.start(47800, "Test room", "", err));
    if (!room.running()) {
        std::printf("note: no room on this computer (%s)\n", err.c_str());
        return;
    }
    const uint16_t port = room.port();
    mp::Client a, b;
    a.connect("127.0.0.1", port, "Alice", "", room.hostKey());
    MCHECK(waitFor([&] { return a.inRoom() && a.view().players.size() == 1; }));
    b.connect("localhost", port, "Alice", "");  // the same name: made unique
    MCHECK(waitFor([&] { return b.inRoom() && a.view().players.size() == 2 && b.view().players.size() == 2; }));
    auto va = a.view(), vb = b.view();
    MCHECK(va.host && !vb.host);
    MCHECK(va.room == "Test room");
    MCHECK(va.me != vb.me && va.me != 0 && vb.me != 0);
    const mp::Player* pb = a.findIn(va, vb.me);
    MCHECK(pb && pb->name == "Alice 2");
    MCHECK(room.players() == 2);

    // Chat: both see it, with its name; too many at once are dropped.
    b.say("hello\x07 there");
    MCHECK(waitFor([&] {
        auto c = a.chat();
        return !c.empty() && c.back().text == "hello there";
    }));
    if (!a.chat().empty()) MCHECK(a.chat().back().name == "Alice 2" && a.chat().back().from == vb.me);
    const uint64_t before = b.chatCount();
    for (int i = 0; i < 12; ++i) b.say("spam " + std::to_string(i));
    nap(400);
    MCHECK(b.chatCount() - before <= 5);

    // Only the host picks; the others say whether they have it.
    b.pick({"x", "Not yours", "Hard", 1.0f, 0});
    nap(200);
    MCHECK(a.view().song.seq == 0);
    a.pick({"songs/test", "Test Song", "Hard", 1.5f, 0});
    MCHECK(waitFor([&] { return b.view().song.seq == 1; }));
    vb = b.view();
    MCHECK(vb.song.title == "Test Song" && vb.song.diff == "Hard" && vb.song.songId == "songs/test" && std::fabs(vb.song.rate - 1.5f) < 1e-6f);
    b.hasSong(vb.song.seq, true);
    b.setReady(true);
    MCHECK(waitFor([&] {
        const auto v = a.view();
        const mp::Player* p = a.findIn(v, vb.me);
        return p && p->hasSong == 1 && p->ready;
    }));

    // The start: the same moment for both, about 4 s from now.
    b.start();  // not the host: nothing
    nap(200);
    mp::SongPick s;
    double at = 0;
    MCHECK(!b.takeStart(s, at));
    a.start();
    double atA = 0, atB = 0;
    mp::SongPick sa, sb;
    MCHECK(waitFor([&] { return a.takeStart(sa, atA); }));
    MCHECK(waitFor([&] { return b.takeStart(sb, atB); }));
    const double now = mp::steadyNow();
    MCHECK(std::fabs(atA - atB) < 0.05);
    MCHECK(atA > now + 3.0 && atA < now + 4.5);
    MCHECK(sa.title == "Test Song" && sb.seq == 1);

    // Scores, any size.
    const std::string huge = "123456789012345678901234567890123456789";
    b.score(huge, "7", 98.5f, 4321, 0.5f, 0);
    MCHECK(waitFor([&] {
        const auto v = a.view();
        const mp::Player* p = a.findIn(v, vb.me);
        return p && p->score == huge;
    }));
    {
        const auto v = a.view();
        const mp::Player* p = a.findIn(v, vb.me);
        MCHECK(p && p->misses == "7" && p->combo == 4321 && std::fabs(p->acc - 98.5f) < 1e-4f && std::fabs(p->progress - 0.5f) < 1e-6f);
        MCHECK(p && p->inSong);
    }
    b.score("not a number", "", 0, 0, 1.0f, 1);  // finished
    MCHECK(waitFor([&] {
        const auto v = a.view();
        const mp::Player* p = a.findIn(v, vb.me);
        return p && p->songState == 1 && !p->inSong && p->score == "0";
    }));

    // Voice: to the others, not back to who spoke.
    a.voice("frame-from-a");
    uint32_t from = 0;
    std::string frame;
    MCHECK(waitFor([&] { return b.takeVoice(from, frame); }));
    MCHECK(from == va.me && frame == "frame-from-a");
    nap(150);
    MCHECK(!a.takeVoice(from, frame));
    MCHECK(waitFor([&] {
        const auto v = b.view();
        const mp::Player* p = b.findIn(v, va.me);
        return p && p->voiceAt > 0;
    }));

    // A ping was measured (on this computer: a few ms).
    MCHECK(waitFor([&] { return a.view().pingMs >= 0 && a.view().pingMs < 500; }));

    // While the song is played (the host is still in it) no other is picked.
    a.pick({"songs/other", "Other Song", "Easy", 1.0f, 0});
    nap(200);
    MCHECK(a.view().song.seq == 1 && b.view().song.title == "Test Song");

    // The host stops the song: both hear it, and the next can be picked.
    a.abort();
    MCHECK(waitFor([&] { return b.takeAbort(); }));
    MCHECK(waitFor([&] {
        const auto v = a.view();
        return std::none_of(v.players.begin(), v.players.end(), [](const mp::Player& x) { return x.inSong; });
    }));
    a.pick({"songs/other", "Other Song", "Easy", 1.0f, 0});
    MCHECK(waitFor([&] { return b.view().song.seq == 2 && b.view().song.title == "Other Song"; }));

    // A kick: the player is told why; the room goes back to one.
    a.kick(vb.me);
    MCHECK(waitFor([&] { return b.status() == mp::Client::Status::Failed; }));
    MCHECK(b.error().find("leave") != std::string::npos);
    MCHECK(waitFor([&] { return a.view().players.size() == 1 && room.players() == 1; }));

    // A wrong password and a full room turn players away.
    room.stop();
    MCHECK(!room.running());
    MCHECK(waitFor([&] { return a.status() != mp::Client::Status::InRoom; }));
    MCHECK(room.start(47800, "Locked", "secret", err));
    mp::Client c;
    c.connect("127.0.0.1", room.port(), "Carol", "wrong");
    MCHECK(waitFor([&] { return c.status() == mp::Client::Status::Failed; }));
    MCHECK(c.error() == "wrong password");
    c.connect("127.0.0.1", room.port(), "Carol", "secret");
    MCHECK(waitFor([&] { return c.inRoom(); }));
    MCHECK(waitFor([&] { return c.view().host; }));  // the first one in leads a room no game claimed
    // When the leader leaves, the next one leads.
    mp::Client d;
    d.connect("127.0.0.1", room.port(), "Dan", "secret");
    MCHECK(waitFor([&] { return d.inRoom() && d.view().players.size() == 2; }));
    MCHECK(!d.view().host);
    c.leave();
    MCHECK(waitFor([&] { return d.view().host && d.view().players.size() == 1; }));
    bool saidSo = false;
    for (const auto& line : d.chat())
        if (line.from == 0 && line.text.find("leads the room") != std::string::npos) saidSo = true;
    MCHECK(saidSo);
    d.leave();
    // Nobody at the address: a plain reason.
    mp::Client e;
    e.connect("127.0.0.1", 1, "Eve", "");
    MCHECK(waitFor([&] { return e.status() == mp::Client::Status::Failed; }, 8.0));
    MCHECK(!e.error().empty());
    room.stop();
    // The room's log (for --mp-server).
    bool logged = false;
    for (const auto& line : room.takeLog())
        if (line.find("Dan joined") != std::string::npos) logged = true;
    MCHECK(logged);
}

void testLan() {
    mp::LanBrowser browser;
    if (!browser.open()) {
        std::printf("note: the LAN port is taken here; its list is not tested\n");
        return;
    }
    mp::LanBeacon beacon;
    MCHECK(beacon.open());
    bool heard = false;
    MCHECK(waitFor([&] {
        beacon.say(47634, "Lan room\x01", 3, "127.0.0.1");
        for (const auto& r : browser.poll())
            if (r.port == 47634 && r.name == "Lan room " && r.players == 3 && r.address == "127.0.0.1") heard = true;
        return heard;
    }, 3.0));
    MCHECK(heard);
    MCHECK(!browser.poll().empty());
    beacon.close();
    browser.close();
    MCHECK(browser.poll().empty());
}

void testVoiceCodec() {
    voice::Encoder enc;
    std::vector<int16_t> pcm(voice::kFrame);
    double errSum = 0, sigSum = 0;
    uint16_t lastSeq = 0;
    for (int f = 0; f < 20; ++f) {
        for (int i = 0; i < voice::kFrame; ++i) {
            const double t = double(f * voice::kFrame + i) / voice::kRate;
            pcm[size_t(i)] = int16_t(8000 * std::sin(2 * 3.14159265358979 * 440 * t) + 3000 * std::sin(2 * 3.14159265358979 * 1250 * t));
        }
        const std::string frame = enc.encode(pcm.data(), voice::kFrame);
        MCHECK(frame.size() == 165);  // 5 + 319 samples at 4 bits
        std::vector<int16_t> back;
        uint16_t seq = 99;
        MCHECK(voice::decode(frame, back, &seq));
        MCHECK(back.size() == size_t(voice::kFrame));
        MCHECK(seq == uint16_t(f));
        if (f > 0) MCHECK(seq == uint16_t(lastSeq + 1));
        lastSeq = seq;
        if (f >= 2 && back.size() == pcm.size())
            for (size_t i = 0; i < pcm.size(); ++i) {
                const double e = double(back[i]) - pcm[i];
                errSum += e * e;
                sigSum += double(pcm[i]) * pcm[i];
            }
    }
    const double snr = 10 * std::log10(sigSum / std::max(1.0, errSum));
    MCHECK(snr > 20);  // speech stays clear
    // An odd count: no half byte left over.
    const std::string odd = enc.encode(pcm.data(), 101);
    std::vector<int16_t> back;
    MCHECK(voice::decode(odd, back) && back.size() == 101);
    MCHECK(!voice::decode("abc", back));
    std::string bad = odd;
    bad[4] = char(89);  // no such step
    MCHECK(!voice::decode(bad, back));
    // Level: silence, then loud.
    std::vector<int16_t> quiet(320, 0), loud(320, 16000);
    MCHECK(voice::level(quiet.data(), 320) == 0.0f);
    MCHECK(std::fabs(voice::level(loud.data(), 320) - 16000.0f / 32768.0f) < 1e-4f);
}

}  // namespace

void runMpTests() {
    testBytes();
    testRoomCodes();
    testFraming();
    testRoom();
    testLan();
    testVoiceCodec();
}
