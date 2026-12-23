// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

#include "mp_room.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace gh::mp {

namespace {
uint64_t randomKey() {
    std::random_device rd;
    return (uint64_t(rd()) << 32) ^ uint64_t(rd()) ^ uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
}

// A chat line or a name as the room passes it: no control characters, at most `max` bytes, whole UTF-8 letters.
std::string cleanText(const std::string& s, size_t max) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + n > s.size()) {  // not UTF-8: left out
            ++i;
            continue;
        }
        bool ok = true;
        for (size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) ok = false;
        if (!ok) {
            ++i;
            continue;
        }
        if (n == 1 && (c < 0x20 || c == 0x7F)) {
            if (c == '\t') out.push_back(' ');
            ++i;
            continue;
        }
        if (out.size() + n > max) break;
        out.append(s, i, n);
        i += n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    size_t lead = 0;
    while (lead < out.size() && out[lead] == ' ') ++lead;
    return out.substr(lead);
}

std::string digitsOnly(const std::string& s, size_t max = 200) {
    std::string d;
    for (const char c : s)
        if ((c >= '0' && c <= '9') || (c == '-' && d.empty())) d.push_back(c);
    if (d.empty() || d == "-") d = "0";
    return d.size() > max ? d.substr(0, max) : d;
}
}  // namespace

std::string cleanName(const std::string& s, size_t max) {
    std::string n = cleanText(s, max);
    return n.empty() ? std::string("Player") : n;
}

// ================================================================== Server ==

struct Server::Peer {
    std::unique_ptr<Conn> conn;
    Player p;
    bool hello = false;
    double joinedAt = 0, heardAt = 0;
    std::deque<double> chats;  // when it last talked (5 lines in 4 s at most)
};

Server::~Server() { stop(); }

bool Server::start(uint16_t port, const std::string& roomName, const std::string& password, std::string& err) {
    stop();
    netInit();
    std::string e;
    bool ok = false;
    for (int i = 0; i < 10 && !ok; ++i) ok = listener_.listen(uint16_t(port + i), e);
    if (!ok) {
        err = e;
        return false;
    }
    port_ = listener_.port();
    hostKey_ = randomKey();
    name_ = cleanName(roomName, 40);
    password_ = password;
    stop_ = false;
    running_ = true;
    thread_ = std::thread([this] { run(); });
    return true;
}

void Server::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    listener_.close();
    running_ = false;
    players_ = 0;
}

std::vector<std::string> Server::takeLog() {
    std::lock_guard<std::mutex> lk(logM_);
    std::vector<std::string> v;
    v.swap(log_);
    return v;
}

void Server::run() {
    std::vector<std::unique_ptr<Peer>> peers;
    LanBeacon beacon;
    beacon.open();
    uint32_t nextId = 1;
    SongPick song;
    uint32_t hostId = 0;
    const double t0 = steadyNow();
    auto nowMs = [&] { return uint64_t((steadyNow() - t0) * 1000.0); };
    double beaconAt = -10;
    auto logLine = [&](const std::string& s) {
        std::lock_guard<std::mutex> lk(logM_);
        log_.push_back(s);
        if (log_.size() > 500) log_.erase(log_.begin());
    };
    auto inRoom = [&](const std::unique_ptr<Peer>& x) { return x->hello && x->conn && x->conn->open(); };
    auto sendAll = [&](uint8_t type, const std::string& payload, uint32_t except = 0) {
        for (auto& x : peers)
            if (inRoom(x) && x->p.id != except) x->conn->send(type, payload);
    };
    auto lobby = [&] {
        Writer w;
        int n = 0;
        for (auto& x : peers) n += inRoom(x) ? 1 : 0;
        w.str(name_, 40).u16(uint16_t(n));
        for (auto& x : peers) {
            if (!inRoom(x)) continue;
            const Player& p = x->p;
            w.u32(p.id).str(p.name, 64).u8(uint8_t((p.id == hostId ? 1 : 0) | (p.ready ? 2 : 0) | (p.inSong ? 4 : 0)));
            w.u8(uint8_t(int8_t(p.hasSong))).u16(uint16_t(std::clamp(p.pingMs, -1, 30000) + 1));
        }
        w.u32(song.seq).str(song.songId, 512).str(song.title, 200).str(song.diff, 100).f32(song.rate);
        sendAll(kLobby, w.b);
        players_ = n;
    };
    auto announce = [&](const std::string& text) {
        Writer w;
        w.u32(0).str("").str(text, 300);
        sendAll(kChatOf, w.b);
        logLine(text);
    };
    auto newHost = [&] {
        hostId = 0;
        for (auto& x : peers)
            if (inRoom(x)) {
                hostId = x->p.id;
                announce(x->p.name + " leads the room now.");
                break;
            }
    };

    while (!stop_.load()) {
        std::vector<intptr_t> socks = {listener_.socket()};
        for (auto& x : peers)
            if (x->conn) socks.push_back(x->conn->socket());
        waitReadable(socks, 20);
        const double now = steadyNow();
        // Who knocks: let in, to say Hello within 10 s.
        while (auto c = listener_.accept()) {
            if (peers.size() >= size_t(kMaxPlayers) + 4) break;  // more than the room takes, knocking: left out
            auto x = std::make_unique<Peer>();
            x->conn = std::move(c);
            x->joinedAt = x->heardAt = now;
            peers.push_back(std::move(x));
        }
        bool changed = false;
        std::vector<std::pair<uint8_t, std::string>> got;
        for (auto& xp : peers) {
            Peer& x = *xp;
            got.clear();
            const bool alive = x.conn->pump(got);
            if (!got.empty()) x.heardAt = now;
            for (auto& [type, payload] : got) {
                Reader r(payload);
                if (!x.hello) {
                    if (type != kHello) {
                        x.conn->close();
                        break;
                    }
                    const uint16_t proto = r.u16();
                    const std::string name = cleanName(r.str(200));
                    const std::string pw = r.str(200);
                    const uint64_t key = r.u64();
                    std::string why;
                    int count = 0;
                    for (auto& o : peers) count += inRoom(o) ? 1 : 0;
                    if (!r.ok || proto != kProtocol) why = "this room runs another version of Pulseforge Rewrite";
                    else if (!password_.empty() && pw != password_) why = "wrong password";
                    else if (count >= kMaxPlayers) why = "the room is full";
                    if (!why.empty()) {
                        x.conn->send(kReject, Writer().str(why).b);
                        x.conn->flush();
                        x.conn->close();
                        break;
                    }
                    // Its name, made unique in the room.
                    std::string unique = name;
                    for (int k = 2; std::any_of(peers.begin(), peers.end(), [&](const std::unique_ptr<Peer>& o) {
                             return inRoom(o) && o->p.name == unique;
                         });
                         ++k)
                        unique = name + " " + std::to_string(k);
                    x.hello = true;
                    x.p = Player{};
                    x.p.id = nextId++;
                    x.p.name = unique;
                    if (key == hostKey_ || hostId == 0) hostId = x.p.id;
                    x.conn->send(kWelcome, Writer().u32(x.p.id).str(name_, 40).b);
                    announce(unique + " joined" + (x.p.id == hostId ? " and leads the room." : "."));
                    changed = true;
                    continue;
                }
                Player& p = x.p;
                const bool isHost = p.id == hostId;
                switch (type) {
                    case kReady:
                        p.ready = r.u8() != 0;
                        changed = true;
                        break;
                    case kPick:
                        if (!isHost) break;
                        if (std::any_of(peers.begin(), peers.end(), [&](const std::unique_ptr<Peer>& o) { return inRoom(o) && o->p.inSong; }))
                            break;  // its song is being played: stopped (kAbort) or ended first
                        song.songId = r.str(512);
                        song.title = cleanText(r.str(200), 200);
                        song.diff = cleanText(r.str(100), 100);
                        song.rate = std::clamp(r.f32(), 0.05f, 100.0f);
                        if (!r.ok) break;
                        ++song.seq;
                        for (auto& o : peers) {
                            o->p.ready = false;
                            o->p.hasSong = -1;
                        }
                        announce(p.name + " picked " + song.title + " (" + song.diff + ").");
                        changed = true;
                        break;
                    case kHasSong: {
                        const uint32_t seq = r.u32();
                        const int has = r.u8();
                        if (r.ok && seq == song.seq) {
                            p.hasSong = has ? 1 : 0;
                            changed = true;
                        }
                        break;
                    }
                    case kStart: {
                        if (!isHost || song.seq == 0) break;
                        if (std::any_of(peers.begin(), peers.end(), [&](const std::unique_ptr<Peer>& o) { return inRoom(o) && o->p.inSong; }))
                            break;  // one song at a time
                        const uint64_t at = nowMs() + 4000;  // time for everyone to load it
                        for (auto& o : peers) {
                            if (!inRoom(o)) continue;
                            Player& q = o->p;
                            q.inSong = q.hasSong == 1 || q.id == hostId;
                            q.score = q.misses = "0";
                            q.acc = q.progress = 0;
                            q.combo = 0;
                            q.songState = 0;
                            q.ready = false;
                        }
                        sendAll(kStartAt, Writer().u32(song.seq).u64(at).b);
                        announce(song.title + " starts.");
                        changed = true;
                        break;
                    }
                    case kAbort:
                        if (!isHost) break;
                        for (auto& o : peers) o->p.inSong = false;
                        sendAll(kAbort, "");
                        announce(p.name + " stopped the song.");
                        changed = true;
                        break;
                    case kPing: {
                        const uint64_t theirs = r.u64();
                        const int rtt = int(r.u16()) - 1;
                        if (!r.ok) break;
                        x.conn->send(kPong, Writer().u64(theirs).u64(nowMs()).b);
                        if (rtt >= 0 && (p.pingMs < 0 || std::abs(rtt - p.pingMs) > 15)) {
                            p.pingMs = rtt;
                            changed = true;
                        }
                        break;
                    }
                    case kChat: {
                        const std::string text = cleanText(r.str(1000), 300);
                        while (!x.chats.empty() && now - x.chats.front() > 4.0) x.chats.pop_front();
                        if (text.empty() || x.chats.size() >= 5) break;  // 5 lines in 4 s at most
                        x.chats.push_back(now);
                        sendAll(kChatOf, Writer().u32(p.id).str(p.name, 64).str(text, 300).b);
                        logLine(p.name + ": " + text);
                        break;
                    }
                    case kScore: {
                        p.score = digitsOnly(r.str(400));
                        p.misses = digitsOnly(r.str(400));
                        p.acc = r.f32();
                        p.combo = r.u32();
                        p.progress = std::clamp(r.f32(), 0.0f, 1.0f);
                        p.songState = std::clamp(int(r.u8()), 0, 2);
                        if (!r.ok) break;
                        Writer w;
                        w.u32(p.id).str(p.score, 400).str(p.misses, 400).f32(p.acc).u32(p.combo).f32(p.progress).u8(uint8_t(p.songState));
                        sendAll(kScoreOf, w.b);
                        if (p.songState != 0 && p.inSong) {
                            p.inSong = false;
                            changed = true;
                        }
                        break;
                    }
                    case kVoice:
                        if (payload.size() > 4096) break;
                        sendAll(kVoiceOf, Writer().u32(p.id).raw(payload).b, p.id);
                        break;
                    case kKick: {
                        const uint32_t id = r.u32();
                        if (!isHost || id == p.id) break;
                        for (auto& o : peers)
                            if (inRoom(o) && o->p.id == id) {
                                o->conn->send(kReject, Writer().str("the room's leader asked you to leave").b);
                                o->conn->flush();
                                o->conn->close();
                            }
                        break;
                    }
                    default: break;
                }
            }
            if (!alive) x.conn->close();
            // A player not heard of in 20 s (its pings stopped): gone.
            if (x.conn->open() && now - x.heardAt > (x.hello ? 20.0 : 10.0)) x.conn->close();
        }
        // Who left.
        for (auto it = peers.begin(); it != peers.end();) {
            Peer& x = **it;
            if (x.conn->open()) {
                ++it;
                continue;
            }
            const bool was = x.hello;
            const std::string name = x.p.name;
            const bool wasHost = was && x.p.id == hostId;
            it = peers.erase(it);
            if (was) {
                announce(name + " left.");
                if (wasHost) newHost();
                changed = true;
            }
        }
        if (changed) lobby();
        for (auto& x : peers) x->conn->flush();
        if (now - beaconAt >= 1.0) {
            beaconAt = now;
            beacon.say(port_, name_, players_.load());
        }
    }
    for (auto& x : peers) {
        if (!x->hello) continue;
        x->conn->send(kReject, Writer().str("the room closed").b);
        x->conn->flush();
    }
    peers.clear();
    beacon.close();
    running_ = false;
}

// ================================================================== Client ==

Client::~Client() { leave(); }

void Client::connect(const std::string& host, uint16_t port, const std::string& name, const std::string& password, uint64_t hostKey) {
    leave();
    {
        std::lock_guard<std::mutex> lk(m_);
        status_ = Status::Connecting;
        error_.clear();
        view_ = View{};
        chat_.clear();
        chatCount_ = 0;
        out_.clear();
        voiceIn_.clear();
        startPending_ = abortPending_ = false;
        offsetMs_ = 0;
        bestRtt_ = 1e9;
        lastRtt_ = -1;
    }
    stop_ = false;
    thread_ = std::thread([this, host, port, name, password, hostKey] { run(host, port, name, password, hostKey); });
}

void Client::leave() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> lk(m_);
    if (status_ == Status::Connecting || status_ == Status::InRoom) status_ = Status::Idle;
}

Client::Status Client::status() const {
    std::lock_guard<std::mutex> lk(m_);
    return status_;
}

std::string Client::error() const {
    std::lock_guard<std::mutex> lk(m_);
    return error_;
}

Client::View Client::view() const {
    std::lock_guard<std::mutex> lk(m_);
    View v = view_;
    v.pingMs = lastRtt_;
    return v;
}

const Player* Client::findIn(const View& v, uint32_t id) const {
    for (const Player& p : v.players)
        if (p.id == id) return &p;
    return nullptr;
}

std::vector<ChatLine> Client::chat(size_t n) const {
    std::lock_guard<std::mutex> lk(m_);
    const size_t from = chat_.size() > n ? chat_.size() - n : 0;
    return std::vector<ChatLine>(chat_.begin() + std::ptrdiff_t(from), chat_.end());
}

uint64_t Client::chatCount() const {
    std::lock_guard<std::mutex> lk(m_);
    return chatCount_;
}

void Client::queue(uint8_t type, std::string payload) {
    std::lock_guard<std::mutex> lk(m_);
    if (status_ != Status::InRoom && status_ != Status::Connecting) return;
    if (out_.size() > 2000) return;  // the room not taking them: not piled up
    out_.emplace_back(type, std::move(payload));
}

void Client::setReady(bool ready) { queue(kReady, Writer().u8(ready ? 1 : 0).b); }
void Client::pick(const SongPick& s) {
    queue(kPick, Writer().str(s.songId, 512).str(s.title, 200).str(s.diff, 100).f32(s.rate).b);
}
void Client::hasSong(uint32_t seq, bool has) { queue(kHasSong, Writer().u32(seq).u8(has ? 1 : 0).b); }
void Client::start() { queue(kStart, ""); }
void Client::abort() { queue(kAbort, ""); }
void Client::kick(uint32_t id) { queue(kKick, Writer().u32(id).b); }
void Client::say(const std::string& text) {
    const std::string t = cleanText(text, 300);
    if (!t.empty()) queue(kChat, Writer().str(t, 300).b);
}
void Client::score(const std::string& sc, const std::string& misses, float acc, uint32_t combo, float progress, int state) {
    queue(kScore, Writer().str(digitsOnly(sc, 400), 400).str(digitsOnly(misses, 400), 400).f32(acc).u32(combo).f32(progress).u8(uint8_t(state)).b);
}
void Client::voice(const std::string& frame) {
    std::lock_guard<std::mutex> lk(m_);
    if (status_ != Status::InRoom) return;
    // Voice that cannot go at once is not worth sending late: at most 10 frames waiting.
    if (std::count_if(out_.begin(), out_.end(), [](const auto& o) { return o.first == kVoice; }) >= 10) return;
    out_.emplace_back(kVoice, frame);
}

bool Client::takeVoice(uint32_t& from, std::string& frame) {
    std::lock_guard<std::mutex> lk(m_);
    if (voiceIn_.empty()) return false;
    from = voiceIn_.front().first;
    frame = std::move(voiceIn_.front().second);
    voiceIn_.pop_front();
    return true;
}

bool Client::takeStart(SongPick& song, double& at) {
    std::lock_guard<std::mutex> lk(m_);
    if (!startPending_) return false;
    startPending_ = false;
    song = startSong_;
    at = startAt_;
    return true;
}

bool Client::takeAbort() {
    std::lock_guard<std::mutex> lk(m_);
    const bool a = abortPending_;
    abortPending_ = false;
    return a;
}

double Client::roomToLocal(uint64_t roomMs) const {
    std::lock_guard<std::mutex> lk(m_);
    return (double(roomMs) - offsetMs_) / 1000.0;
}

void Client::handle(uint8_t type, const std::string& payload) {
    Reader r(payload);
    std::lock_guard<std::mutex> lk(m_);
    auto addChat = [&](ChatLine c) {
        chat_.push_back(std::move(c));
        ++chatCount_;
        while (chat_.size() > 200) chat_.pop_front();
    };
    switch (type) {
        case kWelcome:
            view_.me = r.u32();
            view_.room = r.str(40);
            status_ = Status::InRoom;
            break;
        case kReject:
            error_ = r.str(300);
            if (error_.empty()) error_ = "the room turned you away";
            status_ = Status::Failed;
            stop_ = true;
            break;
        case kLobby: {
            View v;
            v.me = view_.me;
            v.room = r.str(40);
            const int n = r.u16();
            for (int i = 0; i < n && r.ok; ++i) {
                Player p;
                p.id = r.u32();
                p.name = r.str(64);
                const uint8_t flags = r.u8();
                p.host = flags & 1;
                p.ready = flags & 2;
                p.inSong = flags & 4;
                p.hasSong = int(int8_t(r.u8()));
                p.pingMs = int(r.u16()) - 1;
                // The song's figures and the voice stay as they were.
                for (const Player& old : view_.players)
                    if (old.id == p.id) {
                        p.score = old.score;
                        p.misses = old.misses;
                        p.acc = old.acc;
                        p.combo = old.combo;
                        p.progress = old.progress;
                        p.songState = old.songState;
                        p.voiceAt = old.voiceAt;
                    }
                if (p.id == v.me) v.host = p.host;
                v.players.push_back(p);
            }
            v.song.seq = r.u32();
            v.song.songId = r.str(512);
            v.song.title = r.str(200);
            v.song.diff = r.str(100);
            v.song.rate = r.f32();
            if (r.ok) view_ = v;
            break;
        }
        case kPong: {
            const uint64_t mine = r.u64(), room = r.u64();
            if (!r.ok) break;
            const double now = steadyNow() * 1000.0;
            const double rtt = std::max(0.0, now - double(mine));
            lastRtt_ = int(rtt + 0.5);
            // The ping that came back fastest says the room's clock best; an
            // old best counts a little less each time, so a drift is followed.
            bestRtt_ += 2.0;
            if (rtt <= bestRtt_) {
                bestRtt_ = rtt;
                offsetMs_ = double(room) - (double(mine) + rtt / 2.0);
            }
            break;
        }
        case kChatOf: {
            ChatLine c;
            c.from = r.u32();
            c.name = r.str(64);
            c.text = r.str(300);
            if (r.ok) addChat(std::move(c));
            break;
        }
        case kStartAt: {
            const uint32_t seq = r.u32();
            const uint64_t at = r.u64();
            if (!r.ok || seq != view_.song.seq) break;
            startSong_ = view_.song;
            startAt_ = (double(at) - offsetMs_) / 1000.0;
            startPending_ = true;
            abortPending_ = false;
            for (Player& p : view_.players) {
                p.score = p.misses = "0";
                p.acc = p.progress = 0;
                p.combo = 0;
                p.songState = 0;
            }
            break;
        }
        case kScoreOf: {
            const uint32_t id = r.u32();
            Player q;
            q.score = r.str(400);
            q.misses = r.str(400);
            q.acc = r.f32();
            q.combo = r.u32();
            q.progress = r.f32();
            q.songState = r.u8();
            if (!r.ok) break;
            for (Player& p : view_.players)
                if (p.id == id) {
                    p.score = q.score;
                    p.misses = q.misses;
                    p.acc = q.acc;
                    p.combo = q.combo;
                    p.progress = q.progress;
                    p.songState = q.songState;
                }
            break;
        }
        case kVoiceOf: {
            const uint32_t id = r.u32();
            if (!r.ok) break;
            for (Player& p : view_.players)
                if (p.id == id) p.voiceAt = steadyNow();
            voiceIn_.emplace_back(id, r.rest());
            while (voiceIn_.size() > 100) voiceIn_.pop_front();
            break;
        }
        case kAbort:
            abortPending_ = true;
            startPending_ = false;
            break;
        default: break;
    }
}

void Client::run(std::string host, uint16_t port, std::string name, std::string password, uint64_t hostKey) {
    std::string err;
    std::unique_ptr<Conn> conn = connectTo(host, port, 6000, err);
    if (!conn) {
        std::lock_guard<std::mutex> lk(m_);
        error_ = err;
        status_ = Status::Failed;
        return;
    }
    conn->send(kHello, Writer().u16(kProtocol).str(cleanName(name), 64).str(password, 200).u64(hostKey).b);
    double pingAt = -10;
    int pings = 0;
    const double started = steadyNow();
    std::vector<std::pair<uint8_t, std::string>> got, out;
    while (!stop_.load()) {
        {
            std::lock_guard<std::mutex> lk(m_);
            out.swap(out_);
        }
        for (auto& [type, payload] : out) conn->send(type, payload);
        out.clear();
        const double now = steadyNow();
        // Pings: five at once for the room's clock, then one a second.
        if (now - pingAt >= (pings < 5 ? 0.15 : 1.0)) {
            pingAt = now;
            ++pings;
            int rtt;
            {
                std::lock_guard<std::mutex> lk(m_);
                rtt = lastRtt_;
            }
            conn->send(kPing, Writer().u64(uint64_t(now * 1000.0)).u16(uint16_t(std::clamp(rtt, -1, 30000) + 1)).b);
        }
        if (!conn->flush()) break;
        waitReadable({conn->socket()}, 10);
        got.clear();
        const bool alive = conn->pump(got);
        for (auto& [type, payload] : got) handle(type, payload);
        if (!alive) break;
        {
            std::lock_guard<std::mutex> lk(m_);
            if (status_ == Status::Connecting && now - started > 10.0) {
                error_ = "the room did not answer";
                status_ = Status::Failed;
                break;
            }
        }
    }
    std::lock_guard<std::mutex> lk(m_);
    if (status_ == Status::InRoom || status_ == Status::Connecting) {
        if (!stop_.load()) {
            error_ = "the connection to the room was lost";
            status_ = Status::Closed;
        }
    }
}

Server& hostServer() {
    static Server s;
    return s;
}

Client& client() {
    static Client c;
    return c;
}

// ============================================================ --mp-server ==

namespace {
std::atomic<bool> gStop{false};
void onStopSignal(int) { gStop = true; }
}  // namespace

int runDedicated(int argc, char** argv) {
    uint16_t port = kPort;
    std::string name = "Pulseforge Rewrite room", password;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--mp-server" && i + 1 < argc && argv[i + 1][0] != '-') {
            const long p = std::strtol(argv[++i], nullptr, 10);
            if (p > 0 && p < 65536) port = uint16_t(p);
        } else if (a == "--mp-name" && i + 1 < argc) {
            name = argv[++i];
        } else if (a == "--mp-password" && i + 1 < argc) {
            password = argv[++i];
        }
    }
#if defined(_WIN32)
    // The game is a windowed program: what the room says goes to the console
    // it was started from (or a new one).
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
    FILE* io = nullptr;
    if (freopen_s(&io, "CONOUT$", "w", stdout) != 0) io = nullptr;
    if (freopen_s(&io, "CONOUT$", "w", stderr) != 0) io = nullptr;
#endif
    std::signal(SIGINT, onStopSignal);
    std::signal(SIGTERM, onStopSignal);
    Server s;
    std::string err;
    if (!s.start(port, name, password, err)) {
        std::fprintf(stderr, "multiplayer room: %s\n", err.c_str());
        return 1;
    }
    std::printf("Pulseforge Rewrite room \"%s\" on port %u%s. Ctrl+C closes it.\n", cleanName(name, 40).c_str(), unsigned(s.port()),
                password.empty() ? "" : " (with a password)");
    for (const std::string& a : localAddresses())
        std::printf("  join at %s:%u   code %s\n", a.c_str(), unsigned(s.port()), roomCode(a, s.port()).c_str());
    std::fflush(stdout);
    while (!gStop.load() && s.running()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        for (const std::string& line : s.takeLog()) std::printf("%s\n", line.c_str());
        std::fflush(stdout);
    }
    s.stop();
    std::printf("room closed\n");
    return 0;
}

}  // namespace gh::mp
